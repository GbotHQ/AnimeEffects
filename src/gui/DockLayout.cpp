#include "gui/DockLayout.h"

#include <QJsonArray>
#include <QJsonValue>
#include <QPoint>
#include <QSet>
#include <QVariant>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace gui {

namespace {

constexpr int kSashBand = 12;
/// The middle of a group (its 30% centre) is a tab target; the outer band of
/// each edge is a split. The old overlay used the same 3/10 rule.
constexpr int kMiddlePercent = 30;
/// A panel opens at this share of the pane it is split against.
constexpr int kNewPanePercent = 50;

int clampInt(int aValue, int aMin, int aMax) {
    return aValue < aMin ? aMin : (aValue > aMax ? aMax : aValue);
}

bool isHorizontalSide(DockArea aArea) {
    return aArea == DockArea::Left || aArea == DockArea::Right;
}

bool isBeforeSide(DockArea aArea) {
    return aArea == DockArea::Left || aArea == DockArea::Top;
}

QVariantList pointerList(const QVector<DockPanelItem*>& aItems) {
    QVariantList list;
    list.reserve(aItems.size());
    for (DockPanelItem* item : aItems)
        list.push_back(QVariant::fromValue<QObject*>(item));
    return list;
}

} // namespace

// ===========================================================================
// DockPanelItem
// ===========================================================================
DockPanelItem::DockPanelItem(const DockPanelSpec& aSpec, QObject* aParent):
    QObject(aParent),
    mSpec(aSpec) {
}

void DockPanelItem::setState(bool aVisible, bool aFloating, bool aActive, bool aCollapsed,
                             DockArea aArea, const QString& aGroupId) {
    bool changed = false;
    if (mVisible != aVisible) { mVisible = aVisible; changed = true; }
    if (mFloating != aFloating) { mFloating = aFloating; changed = true; }
    if (mActive != aActive) { mActive = aActive; changed = true; }
    if (mCollapsed != aCollapsed) { mCollapsed = aCollapsed; changed = true; }
    if (mArea != aArea) { mArea = aArea; changed = true; }
    if (mGroupId != aGroupId) { mGroupId = aGroupId; changed = true; }
    if (changed)
        emit this->changed();
}

void DockPanelItem::setTabGeometry(int aX, int aWidth) {
    if (mTabX == aX && mTabWidth == aWidth)
        return;
    mTabX = aX;
    mTabWidth = aWidth;
    emit tabGeometryChanged();
}

// ===========================================================================
// DockGroupItem
// ===========================================================================
DockGroupItem::DockGroupItem(QObject* aParent):
    QObject(aParent) {
}

QVariantList DockGroupItem::panels() const {
    return mPanels;
}

void DockGroupItem::setPanels(const QVariantList& aPanels, const QString& aActiveId) {
    bool changed = false;
    if (mPanels.size() != aPanels.size())
        changed = true;
    else {
        for (int i = 0; i < aPanels.size(); ++i) {
            auto* a = qobject_cast<DockPanelItem*>(mPanels.at(i).value<QObject*>());
            auto* b = qobject_cast<DockPanelItem*>(aPanels.at(i).value<QObject*>());
            if (!a || !b || a->id() != b->id()) { changed = true; break; }
        }
    }
    if (changed)
        mPanels = aPanels;

    int index = -1;
    for (int i = 0; i < mPanels.size(); ++i) {
        auto* item = qobject_cast<DockPanelItem*>(mPanels.at(i).value<QObject*>());
        if (item && item->id() == aActiveId) { index = i; break; }
    }
    const bool activeChanged = (mActiveId != aActiveId || mActiveIndex != index);
    mActiveId = aActiveId;
    mActiveIndex = index;

    if (changed)
        emit panelsChanged();
    if (activeChanged)
        emit this->activeChanged();
}

void DockGroupItem::setGeometry(const QRect& aRect, const QRect& aContent, int aStrip,
                                DockArea aArea, bool aChrome, bool aCollapsed) {
    if (mRect == aRect && mContent == aContent && mStrip == aStrip && mArea == aArea
        && mChrome == aChrome && mCollapsed == aCollapsed)
        return;
    mRect = aRect;
    mContent = aContent;
    mStrip = aStrip;
    mArea = aArea;
    mChrome = aChrome;
    mCollapsed = aCollapsed;
    emit geometryChanged();
}

// ===========================================================================
// DockSashItem
// ===========================================================================
DockSashItem::DockSashItem(QObject* aParent):
    QObject(aParent) {
}

void DockSashItem::setGeometry(const QRect& aBand, const QRect& aLine, bool aVertical) {
    if (mBand == aBand && mLine == aLine && mVertical == aVertical)
        return;
    mBand = aBand;
    mLine = aLine;
    mVertical = aVertical;
    emit geometryChanged();
}

void DockSashItem::beginDrag(int aPosition) {
    if (mLayout)
        mLayout->beginSashDrag(mSplitId, mBoundary, aPosition);
}

void DockSashItem::dragTo(int aPosition) {
    if (mLayout)
        mLayout->dragSashTo(aPosition);
}

void DockSashItem::endDrag() {
    if (mLayout)
        mLayout->endSashDrag();
}

// ===========================================================================
// The tree
// ===========================================================================
struct DockLayout::Node {
    enum Kind { Split, Group };

    Kind kind = Group;
    QString id;
    Qt::Orientation orientation = Qt::Horizontal;

    // Split
    std::vector<std::unique_ptr<Node>> children;
    QVector<int> sizes;

    // Group
    QStringList tabs;
    QString active;

    bool collapsed = false;      ///< a sash drag folded this pane away
    bool hidden = false;         ///< a slot toggle hid this group
    bool effectiveCollapsed = false;
    DockGroupItem* item = nullptr;

    // computed
    QRect rect;
    int strip = 0;
    DockArea area = DockArea::None;
    int minW = 0;
    int minH = 0;
    int computedMain = 0;

    bool hasContent() const {
        if (kind == Group)
            return !collapsed && !hidden && !tabs.isEmpty();
        for (const auto& child : children) {
            if (child->hasContent())
                return true;
        }
        return false;
    }
};

// ===========================================================================
// Construction
// ===========================================================================
DockLayout::DockLayout(QObject* aParent):
    QObject(aParent) {
}

DockLayout::~DockLayout() {
    for (DockSashItem* sash : mSashes)
        delete sash;
    for (DockGroupItem* group : mGroupItems)
        delete group;
    for (DockPanelItem* panel : mPanels)
        delete panel;
}

DockPanelItem* DockLayout::registerPanel(const DockPanelSpec& aSpec) {
    if (aSpec.id.isEmpty() || mPanelById.contains(aSpec.id))
        return nullptr;
    auto* item = new DockPanelItem(aSpec, this);
    mPanels.push_back(item);
    mPanelById.insert(aSpec.id, item);
    mLastArea.insert(aSpec.id, aSpec.homeArea);
    if (aSpec.fixed)
        mLastGroupId.insert(aSpec.id, QString());
    return item;
}

DockPanelItem* DockLayout::panel(const QString& aId) const {
    return mPanelById.value(aId);
}

QStringList DockLayout::panelIds() const {
    QStringList ids;
    ids.reserve(mPanels.size());
    for (DockPanelItem* item : mPanels)
        ids.push_back(item->id());
    return ids;
}

// ===========================================================================
// Nodes
// ===========================================================================
DockLayout::Node* DockLayout::makeGroup(const QString& aPanelId) {
    auto* node = new Node();
    node->kind = Node::Group;
    node->id = QStringLiteral("g%1").arg(mNextGroupId++);
    if (!aPanelId.isEmpty()) {
        node->tabs.push_back(aPanelId);
        node->active = aPanelId;
    }
    return node;
}

DockLayout::Node* DockLayout::makeSplit(Qt::Orientation aOrientation) {
    auto* node = new Node();
    node->kind = Node::Split;
    node->id = QStringLiteral("s%1").arg(mNextSplitId++);
    node->orientation = aOrientation;
    return node;
}

void DockLayout::refreshNodeIndex() {
    mGroupOrder.clear();
    mGroupById.clear();
    mSplitById.clear();
    std::function<void(Node*)> walk = [&](Node* aNode) {
        if (aNode->kind == Node::Group) {
            mGroupOrder.push_back(aNode);
            mGroupById.insert(aNode->id, aNode);
            return;
        }
        mSplitById.insert(aNode->id, aNode);
        for (const auto& child : aNode->children)
            walk(child.get());
    };
    if (mRoot)
        walk(mRoot.get());
}

void DockLayout::rebuildViewObjects() {
    for (DockSashItem* sash : mSashes)
        delete sash;
    mSashes.clear();
    for (DockGroupItem* group : mGroupItems)
        delete group;
    mGroupItems.clear();
    mGroupOrder.clear();
    mGroupById.clear();
    mSplitById.clear();

    std::function<void(Node*)> walk = [&](Node* aNode) {
        if (aNode->kind == Node::Group) {
            auto* item = new DockGroupItem(this);
            item->setId(aNode->id);
            aNode->item = item;
            mGroupItems.push_back(item);
            mGroupOrder.push_back(aNode);
            mGroupById.insert(aNode->id, aNode);
            return;
        }
        mSplitById.insert(aNode->id, aNode);
        for (const auto& child : aNode->children)
            walk(child.get());
    };
    if (mRoot)
        walk(mRoot.get());

    std::function<void(Node*)> sashes = [&](Node* aNode) {
        if (aNode->kind == Node::Group)
            return;
        for (int i = 0; i + 1 < int(aNode->children.size()); ++i) {
            auto* sash = new DockSashItem(this);
            sash->mLayout = this;
            sash->mSplitId = aNode->id;
            sash->mBoundary = i;
            mSashes.push_back(sash);
        }
        for (const auto& child : aNode->children)
            sashes(child.get());
    };
    if (mRoot)
        sashes(mRoot.get());
}

DockLayout::Node* DockLayout::groupNode(const QString& aGroupId) const {
    return mGroupById.value(aGroupId);
}

DockLayout::Node* DockLayout::splitNode(const QString& aSplitId) const {
    return mSplitById.value(aSplitId);
}

DockLayout::Node* DockLayout::nodeOfPanel(const QString& aPanelId) const {
    for (Node* group : mGroupOrder) {
        if (group->tabs.contains(aPanelId))
            return group;
    }
    return nullptr;
}

DockLayout::Node* DockLayout::parentOf(const Node* aNode) const {
    if (!mRoot || mRoot.get() == aNode)
        return nullptr;
    std::function<Node*(Node*)> find = [&](Node* aParent) -> Node* {
        if (aParent->kind == Node::Group)
            return nullptr;
        for (const auto& child : aParent->children) {
            if (child.get() == aNode)
                return aParent;
            if (Node* result = find(child.get()))
                return result;
        }
        return nullptr;
    };
    return find(mRoot.get());
}

bool DockLayout::containsCanvas(const Node* aNode) const {
    auto* canvas = mPanelById.value(QStringLiteral("canvas"));
    if (!canvas)
        return false;
    if (aNode->kind == Node::Group)
        return aNode->tabs.contains(canvas->id());
    for (const auto& child : aNode->children) {
        if (containsCanvas(child.get()))
            return true;
    }
    return false;
}

void DockLayout::measure(Node* aNode) {
    if (aNode->kind == Node::Group) {
        int maxW = 0;
        int maxH = 0;
        for (const QString& id : aNode->tabs) {
            if (auto* item = mPanelById.value(id)) {
                maxW = std::max(maxW, item->minWidth());
                maxH = std::max(maxH, item->minHeight());
            }
        }
        const bool chrome = !aNode->tabs.contains(QStringLiteral("canvas"));
        aNode->strip = chrome ? dockMetrics::kTabStripHeight : 0;
        aNode->minW = maxW;
        aNode->minH = maxH + aNode->strip;
        return;
    }
    int mainSum = 0;
    int crossMax = 0;
    for (const auto& child : aNode->children) {
        measure(child.get());
        const int along = aNode->orientation == Qt::Horizontal ? child->minW : child->minH;
        const int across = aNode->orientation == Qt::Horizontal ? child->minH : child->minW;
        if (!child->hasContent())
            continue;
        mainSum += along;
        crossMax = std::max(crossMax, across);
    }
    if (aNode->orientation == Qt::Horizontal) {
        aNode->minW = mainSum;
        aNode->minH = crossMax;
    } else {
        aNode->minW = crossMax;
        aNode->minH = mainSum;
    }
}

void DockLayout::layoutNode(Node* aNode, const QRect& aRect) {
    aNode->rect = aRect;
    if (aNode->kind == Node::Group) {
        aNode->strip = aNode->tabs.contains(QStringLiteral("canvas"))
                           ? 0
                           : dockMetrics::kTabStripHeight;
        return;
    }

    const bool horiz = aNode->orientation == Qt::Horizontal;
    const int count = int(aNode->children.size());
    if (count == 0)
        return;
    const int length = horiz ? aRect.width() : aRect.height();

    QVector<int> pref(count, 0);
    QVector<int> mins(count, 0);
    QVector<int> sizes(count, 0);
    int flex = -1;
    int prefSum = 0;
    for (int i = 0; i < count; ++i) {
        Node* child = aNode->children.at(i).get();
        mins[i] = horiz ? child->minW : child->minH;
        if (i < aNode->sizes.size())
            pref[i] = aNode->sizes.at(i);
        if (!child->hasContent()) {
            pref[i] = 0;
            mins[i] = 0;
        }
        prefSum += pref[i];
        if (containsCanvas(child))
            flex = i;
    }
    if (prefSum <= 0 || aNode->sizes.size() != count) {
        const int even = count > 0 ? std::max(0, length / count) : 0;
        for (int i = 0; i < count; ++i)
            pref[i] = aNode->children.at(i)->hasContent() ? std::max(even, mins[i]) : 0;
        prefSum = 0;
        for (int i = 0; i < count; ++i)
            prefSum += pref[i];
    }
    if (flex < 0 || !aNode->children.at(flex)->hasContent()) {
        int best = -1;
        for (int i = 0; i < count; ++i) {
            if (!aNode->children.at(i)->hasContent())
                continue;
            if (best < 0 || pref[i] > pref[best])
                best = i;
        }
        flex = best;
    }

    sizes = pref;
    if (flex >= 0)
        sizes[flex] += length - prefSum;

    // Lower bounds first.
    for (int i = 0; i < count; ++i)
        sizes[i] = std::max(sizes[i], mins[i]);

    int total = 0;
    for (int size : sizes)
        total += size;
    if (total > length) {
        int over = total - length;
        if (flex >= 0) {
            const int give = std::min(over, std::max(0, sizes[flex] - mins[flex]));
            sizes[flex] -= give;
            over -= give;
        }
        if (over > 0) {
            int capacity = 0;
            for (int i = 0; i < count; ++i) {
                if (i == flex)
                    continue;
                capacity += std::max(0, sizes[i] - mins[i]);
            }
            int removed = 0;
            if (capacity > 0) {
                for (int i = 0; i < count; ++i) {
                    if (i == flex)
                        continue;
                    const int available = std::max(0, sizes[i] - mins[i]);
                    const int cut = int(qint64(over) * available / capacity);
                    sizes[i] -= cut;
                    removed += cut;
                }
            }
            over -= removed;
        }
        if (over > 0) {
            total = 0;
            for (int size : sizes)
                total += size;
            if (total > 0) {
                for (int& size : sizes)
                    size = int(qint64(size) * std::max(0, length) / total);
            }
        }
    }

    int position = horiz ? aRect.x() : aRect.y();
    for (int i = 0; i < count; ++i) {
        Node* child = aNode->children.at(i).get();
        const int size = std::max(0, sizes.at(i));
        QRect childRect = horiz
                              ? QRect(position, aRect.y(), size, aRect.height())
                              : QRect(aRect.x(), position, aRect.width(), size);
        child->computedMain = size;
        child->effectiveCollapsed = aNode->effectiveCollapsed || child->collapsed
                                    || child->hidden;
        layoutNode(child, childRect);
        position += size;
    }
}

void DockLayout::assignAreas() {
    if (!mRoot)
        return;
    std::function<void(Node*, DockArea)> walk = [&](Node* aNode, DockArea aInherited) {
        if (aNode->kind == Node::Group) {
            aNode->area = aNode->tabs.contains(QStringLiteral("canvas"))
                              ? DockArea::None
                              : aInherited;
            aNode->effectiveCollapsed = aNode->effectiveCollapsed || aNode->collapsed
                                        || aNode->hidden;
            return;
        }
        int canvasIndex = -1;
        for (int i = 0; i < int(aNode->children.size()); ++i) {
            if (containsCanvas(aNode->children.at(i).get())) {
                canvasIndex = i;
                break;
            }
        }
        for (int i = 0; i < int(aNode->children.size()); ++i) {
            Node* child = aNode->children.at(i).get();
            DockArea area = aInherited;
            if (area == DockArea::None && canvasIndex >= 0 && !containsCanvas(child)) {
                if (aNode->orientation == Qt::Horizontal)
                    area = i < canvasIndex ? DockArea::Left : DockArea::Right;
                else
                    area = i < canvasIndex ? DockArea::Top : DockArea::Bottom;
            }
            walk(child, area);
        }
    };
    walk(mRoot.get(), DockArea::None);
}

void DockLayout::updateComputedGeometry() {
    if (!mRoot)
        return;
    measure(mRoot.get());
    mRoot->effectiveCollapsed = mRoot->collapsed || mRoot->hidden;
    layoutNode(mRoot.get(), QRect(0, 0, mViewport.width(), mViewport.height()));
    assignAreas();
}

void DockLayout::relayout() {
    if (!mRoot)
        return;
    updateComputedGeometry();
    syncGroupItems();
    syncSashItems();
    syncPanelStates();
    emit layoutChanged();
}

void DockLayout::syncGroupItems() {
    for (Node* node : mGroupOrder) {
        if (!node->item)
            continue;
        const bool chrome = !node->tabs.contains(QStringLiteral("canvas"));
        const bool collapsed = node->effectiveCollapsed;
        QRect content = node->rect;
        if (chrome) {
            content.setTop(content.top() + dockMetrics::kTabStripHeight);
            if (content.height() < 0)
                content.setHeight(0);
        }
        QVector<DockPanelItem*> panels;
        panels.reserve(node->tabs.size());
        for (const QString& id : node->tabs) {
            if (auto* item = mPanelById.value(id))
                panels.push_back(item);
        }
        node->item->setPanels(pointerList(panels), node->active);
        node->item->setGeometry(node->rect, content, node->strip, node->area, chrome, collapsed);
        if (auto* activeItem = mPanelById.value(node->active)) {
            const bool visible = !collapsed && !node->hidden;
            activeItem->setLastDockedContent(content);
            Q_UNUSED(visible);
        }
    }
}

void DockLayout::syncSashItems() {
    for (DockSashItem* sash : mSashes) {
        Node* split = splitNode(sash->splitId());
        if (!split || sash->boundary() + 1 >= int(split->children.size()))
            continue;
        updateSashGeometry(split, sash->boundary(), sash);
    }
}

void DockLayout::updateSashGeometry(Node* aSplit, int aBoundary, DockSashItem* aSash) {
    if (aBoundary < 0 || aBoundary + 1 >= int(aSplit->children.size()))
        return;
    const Node* before = aSplit->children.at(aBoundary).get();
    const Node* after = aSplit->children.at(aBoundary + 1).get();
    const QRect& splitRect = aSplit->rect;
    const bool horiz = aSplit->orientation == Qt::Horizontal;
    QRect line;
    if (horiz) {
        const int x = before->rect.right() + 1;
        line = QRect(x, splitRect.top(), 1, splitRect.height());
    } else {
        const int y = before->rect.bottom() + 1;
        line = QRect(splitRect.left(), y, splitRect.width(), 1);
    }
    QRect band;
    if (horiz) {
        int x = line.x() - kSashBand / 2;
        x = clampInt(x, 0, std::max(0, mViewport.width() - kSashBand));
        band = QRect(x, splitRect.top(), kSashBand, splitRect.height());
    } else {
        int y = line.y() - kSashBand / 2;
        y = clampInt(y, 0, std::max(0, mViewport.height() - kSashBand));
        band = QRect(splitRect.left(), y, splitRect.width(), kSashBand);
    }
    aSash->setGeometry(band, line, horiz);
    Q_UNUSED(after);
}

void DockLayout::syncPanelStates() {
    for (DockPanelItem* item : mPanels) {
        Node* group = nodeOfPanel(item->id());
        const bool floating = item->isFloating() && !group;
        const bool docked = group != nullptr;
        const bool collapsed = docked && group->effectiveCollapsed;
        const bool active = docked && group->active == item->id();
        const DockArea area = docked ? group->area : mLastArea.value(item->id(), item->spec().homeArea);
        const QString groupId = docked ? group->id : QString();
        const bool visible = floating || (docked && !collapsed);
        item->setState(visible, floating, active, collapsed, area, groupId);
    }
}

void DockLayout::collapseSubtree(Node* aNode, bool aCollapsed) {
    aNode->collapsed = aCollapsed;
    if (aNode->kind == Node::Group) {
        aNode->effectiveCollapsed = aCollapsed;
        return;
    }
    for (const auto& child : aNode->children)
        collapseSubtree(child.get(), aCollapsed);
}

// ===========================================================================
// Viewport and default layout
// ===========================================================================
void DockLayout::setViewport(const QSize& aSize) {
    if (mViewport == aSize)
        return;
    mViewport = aSize;
    emit viewportChanged();
    relayout();
}

void DockLayout::buildDefaultLayout() {
    mRoot.reset();
    mGroupOrder.clear();
    mGroupById.clear();
    mSplitById.clear();
    for (DockSashItem* sash : mSashes)
        delete sash;
    mSashes.clear();
    for (DockGroupItem* group : mGroupItems)
        delete group;
    mGroupItems.clear();
    mLastGroupId.clear();
    for (DockPanelItem* item : mPanels)
        mLastArea.insert(item->id(), item->spec().homeArea);

    const auto has = [this](const QString& id) { return mPanelById.contains(id); };

    // The window: Tools above Animation, Canvas beside Tools above Animation,
    // Properties/Exports/Assets in the full-height right column. This matches the
    // pre-QML dock default: the bottom dock spans the left+centre width, so the
    // Tools column stops at Animation and only the right column runs full height.
    const int rightWidth = 320;
    const int toolsWidth = 236;
    const int animationPane = 296 + dockMetrics::kTabStripHeight;
    const int fallbackHeight = 900;
    const int fallbackWidth = 1440;
    const int totalWidth = mViewport.width() > 0 ? mViewport.width() : fallbackWidth;
    const int totalHeight = mViewport.height() > 0 ? mViewport.height() : fallbackHeight;
    const int mainWidth = std::max(200, totalWidth - rightWidth);

    auto* root = makeSplit(Qt::Horizontal);

    auto* mainColumn = new Node();
    mainColumn->kind = Node::Split;
    mainColumn->id = QStringLiteral("s%1").arg(mNextSplitId++);
    mainColumn->orientation = Qt::Vertical;

    auto* topRow = new Node();
    topRow->kind = Node::Split;
    topRow->id = QStringLiteral("s%1").arg(mNextSplitId++);
    topRow->orientation = Qt::Horizontal;

    if (has(QStringLiteral("tools"))) {
        auto tools = std::unique_ptr<Node>(makeGroup(QStringLiteral("tools")));
        tools->tabs = {QStringLiteral("tools")};
        tools->active = QStringLiteral("tools");
        topRow->children.push_back(std::move(tools));
        topRow->sizes.push_back(toolsWidth);
    }

    {
        auto canvas = std::unique_ptr<Node>(makeGroup(QStringLiteral("canvas")));
        canvas->tabs = {QStringLiteral("canvas")};
        canvas->active = QStringLiteral("canvas");
        topRow->children.push_back(std::move(canvas));
        topRow->sizes.push_back(std::max(200, mainWidth - (has(QStringLiteral("tools")) ? toolsWidth : 0)));
    }
    if (topRow->children.size() == 1) {
        // No Tools panel: the canvas takes the whole top row.
        topRow->sizes = {mainWidth};
    }

    mainColumn->children.push_back(std::unique_ptr<Node>(topRow));
    mainColumn->sizes.push_back(std::max(240, totalHeight - (has(QStringLiteral("animation")) ? animationPane : 0)));

    if (has(QStringLiteral("animation"))) {
        auto animation = std::unique_ptr<Node>(makeGroup(QStringLiteral("animation")));
        animation->tabs = {QStringLiteral("animation")};
        animation->active = QStringLiteral("animation");
        mainColumn->children.push_back(std::move(animation));
        mainColumn->sizes.push_back(animationPane);
    }

    root->children.push_back(std::unique_ptr<Node>(mainColumn));
    root->sizes.push_back(mainWidth);

    QVector<QString> rightTabs;
    for (const char* id : {"properties", "exports", "rig", "assets"}) {
        if (has(QString::fromLatin1(id)))
            rightTabs.push_back(QString::fromLatin1(id));
    }
    if (!rightTabs.isEmpty()) {
        auto right = std::unique_ptr<Node>(makeGroup(rightTabs.first()));
        right->tabs = rightTabs;
        right->active = rightTabs.first();
        root->children.push_back(std::move(right));
        root->sizes.push_back(rightWidth);
    }

    mRoot.reset(root);

    // Any registered panel the default does not place is closed but keeps a
    // sensible home; it can be opened from the Panels menu.
    for (DockPanelItem* item : mPanels) {
        item->setState(false, false, false, false, item->spec().homeArea, QString());
        mLastArea.insert(item->id(), item->spec().homeArea);
        mLastGroupId.remove(item->id());
    }

    rebuildViewObjects();
    relayout();
    emit structureChanged();
    emit areaStatesChanged();
}
void DockLayout::resetDefaultLayout() {
    buildDefaultLayout();
}

// ===========================================================================
// Queries
// ===========================================================================
QVariantList DockLayout::groups() const {
    QVariantList list;
    list.reserve(mGroupItems.size());
    for (DockGroupItem* item : mGroupItems)
        list.push_back(QVariant::fromValue<QObject*>(item));
    return list;
}

QVariantList DockLayout::sashes() const {
    QVariantList list;
    list.reserve(mSashes.size());
    for (DockSashItem* sash : mSashes)
        list.push_back(QVariant::fromValue<QObject*>(sash));
    return list;
}

DockGroupItem* DockLayout::group(const QString& aGroupId) const {
    Node* node = groupNode(aGroupId);
    return node ? node->item : nullptr;
}

QString DockLayout::groupIdForPanel(const QString& aPanelId) const {
    Node* node = nodeOfPanel(aPanelId);
    return node ? node->id : QString();
}

QStringList DockLayout::groupTabs(const QString& aGroupId) const {
    Node* node = groupNode(aGroupId);
    return node ? node->tabs : QStringList();
}

QString DockLayout::activePanel(const QString& aGroupId) const {
    Node* node = groupNode(aGroupId);
    return node ? node->active : QString();
}

QRect DockLayout::groupRect(const QString& aGroupId) const {
    Node* node = groupNode(aGroupId);
    return node ? node->rect : QRect();
}

QRect DockLayout::contentRect(const QString& aGroupId) const {
    Node* node = groupNode(aGroupId);
    if (!node)
        return QRect();
    QRect content = node->rect;
    if (node->strip > 0) {
        content.setTop(content.top() + node->strip);
        if (content.height() < 0)
            content.setHeight(0);
    }
    return content;
}

DockArea DockLayout::panelArea(const QString& aPanelId) const {
    Node* node = nodeOfPanel(aPanelId);
    if (node)
        return node->area;
    return mLastArea.value(aPanelId, DockArea::None);
}

QStringList DockLayout::panelsInArea(DockArea aArea) const {
    QStringList panels;
    for (Node* node : mGroupOrder) {
        if (node->area != aArea)
            continue;
        panels.append(node->tabs);
    }
    return panels;
}

bool DockLayout::areaChecked(DockArea aArea) const {
    for (Node* node : mGroupOrder) {
        if (node->area == aArea && node->hasContent())
            return true;
    }
    return false;
}

bool DockLayout::areaAvailable(DockArea aArea) const {
    for (Node* node : mGroupOrder) {
        if (node->area == aArea)
            return true;
    }
    return false;
}

QString DockLayout::dragTitle() const {
    auto* item = mPanelById.value(mDragPanel);
    return item ? item->title() : QString();
}

// ===========================================================================
// Panel actions
// ===========================================================================
void DockLayout::activate(const QString& aPanelId) {
    Node* group = nodeOfPanel(aPanelId);
    if (!group)
        return;
    group->active = aPanelId;
    syncGroupItems();
    syncPanelStates();
    emit layoutChanged();
    emit focusRequested(aPanelId);
}

void DockLayout::activateNext(const QString& aGroupId, int aDelta) {
    Node* group = groupNode(aGroupId);
    if (!group || group->tabs.isEmpty())
        return;
    int index = group->tabs.indexOf(group->active);
    if (index < 0)
        index = 0;
    const int count = group->tabs.size();
    index = ((index + aDelta) % count + count) % count;
    group->active = group->tabs.at(index);
    syncGroupItems();
    syncPanelStates();
    emit panelStateChanged(group->active);
    emit layoutChanged();
    emit focusRequested(group->active);
}

void DockLayout::focusPanel(const QString& aPanelId) {
    Node* group = nodeOfPanel(aPanelId);
    if (group) {
        group->active = aPanelId;
        syncGroupItems();
        syncPanelStates();
        emit layoutChanged();
    }
    emit focusRequested(aPanelId);
}

void DockLayout::closePanel(const QString& aPanelId) {
    auto* item = mPanelById.value(aPanelId);
    if (!item || item->isFixed() || !item->isClosable())
        return;

    if (item->isFloating()) {
        mLastArea.insert(aPanelId, item->area() >= 0 ? DockArea(item->area())
                                                     : item->spec().homeArea);
        item->setState(false, false, false, false, mLastArea.value(aPanelId), QString());
        syncPanelStates();
        emit floatingChanged(aPanelId, false);
        emit panelStateChanged(aPanelId);
        emit areaStatesChanged();
        emit layoutChanged();
        return;
    }

    Node* group = nodeOfPanel(aPanelId);
    if (!group)
        return;
    mLastArea.insert(aPanelId, group->area);
    mLastGroupId.insert(aPanelId, group->id);
    const int index = group->tabs.indexOf(aPanelId);
    mLastTabIndex.insert(aPanelId, index);
    group->tabs.removeAll(aPanelId);
    if (group->active == aPanelId) {
        if (group->tabs.isEmpty())
            group->active.clear();
        else
            group->active = group->tabs.at(clampInt(index, 0, group->tabs.size() - 1));
    }
    if (group->tabs.isEmpty())
        removeNodeFromParent(group);
    else
        pruneEmptyGroups();

    rebuildViewObjects();
    relayout();
    emit structureChanged();
    emit panelStateChanged(aPanelId);
    emit areaStatesChanged();
}

void DockLayout::showPanel(const QString& aPanelId) {
    auto* item = mPanelById.value(aPanelId);
    if (!item)
        return;
    if (item->isFloating()) {
        activate(aPanelId);
        return;
    }
    Node* group = nodeOfPanel(aPanelId);
    if (group) {
        if (group->effectiveCollapsed) {
            // A gesture-collapsed or slot-hidden group comes back at its old
            // size; the stored sibling sizes are untouched.
            std::function<void(Node*)> uncollapse = [&](Node* aNode) {
                if (aNode->kind == Node::Group) {
                    aNode->collapsed = false;
                    aNode->hidden = false;
                    return;
                }
                for (const auto& child : aNode->children)
                    uncollapse(child.get());
            };
            // Unfold every ancestor that is folded.
            std::function<bool(Node*)> unfold = [&](Node* aNode) -> bool {
                if (aNode == group) {
                    uncollapse(group);
                    return true;
                }
                if (aNode->kind == Node::Group)
                    return false;
                for (const auto& child : aNode->children) {
                    if (unfold(child.get())) {
                        aNode->collapsed = false;
                        aNode->hidden = false;
                        return true;
                    }
                }
                return false;
            };
            unfold(mRoot.get());
            relayout();
            emit structureChanged();
        }
        activate(aPanelId);
        return;
    }

    const DockArea fallback = mLastArea.contains(aPanelId) ? mLastArea.value(aPanelId)
                                                           : item->spec().homeArea;
    ensurePanelInLayout(item, fallback);
    rebuildViewObjects();
    relayout();
    emit structureChanged();
    emit areaStatesChanged();
    syncPanelStates();
    emit focusRequested(aPanelId);
}

void DockLayout::togglePanel(const QString& aPanelId) {
    auto* item = mPanelById.value(aPanelId);
    if (!item)
        return;
    Node* group = nodeOfPanel(aPanelId);
    // A tab in a healthy group is "open" even when it is not the active tab; the
    // menu entry must activate (bring forward) that tab, not close it. Only an
    // already-active tab (or a visible floating window) closes on the second click.
    const bool activeDocked = group && !group->effectiveCollapsed && group->active == aPanelId;
    const bool visibleFloating = !group && item->isFloating() && item->isVisible();
    if (activeDocked || visibleFloating)
        closePanel(aPanelId);
    else
        showPanel(aPanelId);
}

void DockLayout::ensurePanelInLayout(DockPanelItem* aItem, DockArea aFallback) {
    if (!aItem || !mRoot)
        return;
    // A group created by an earlier call in the same slot restore has no area
    // yet: the area comes from where the leaf sits relative to the canvas, not
    // from a rectangle. Refresh the computed geometry too, so a split target's
    // extent is the CURRENT one after the previous panel changed the tree.
    updateComputedGeometry();
    refreshNodeIndex();
    // 1. the group the panel last lived in, if it still exists
    const QString remembered = mLastGroupId.value(aItem->id());
    Node* group = groupNode(remembered);
    if (group) {
        const int index = clampInt(mLastTabIndex.value(aItem->id(), group->tabs.size()), 0,
                                   group->tabs.size());
        insertPanelIntoTabGroup(group, aItem->id(), index);
        group->active = aItem->id();
        group->hidden = false;
        group->collapsed = false;
        return;
    }
    // 2. any group in the panel's area, nearest first in tree order
    for (Node* candidate : mGroupOrder) {
        if (candidate->area == aFallback) {
            const int index = clampInt(mLastTabIndex.value(aItem->id(), candidate->tabs.size()), 0,
                                       candidate->tabs.size());
            insertPanelIntoTabGroup(candidate, aItem->id(), index);
            candidate->active = aItem->id();
            candidate->hidden = false;
            candidate->collapsed = false;
            return;
        }
    }
    // 3. make a new group and split the canvas from that side. When the panel
    // was docked before, its last content size is the size to restore: a
    // floated Tools column comes back at its old width, not at half the canvas.
    // A panel that has never been docked has no content rect and opens at the
    // design's 50% share.
    if (aFallback == DockArea::None)
        aFallback = DockArea::Right;
    const QRect lastContent = aItem->lastDockedContent();
    int preferredExtent = 0;
    if (lastContent.isValid()) {
        preferredExtent = isHorizontalSide(aFallback)
                              ? lastContent.width()
                              : lastContent.height() + dockMetrics::kTabStripHeight;
    }
    auto* fresh = makeGroup(aItem->id());
    Node* canvas = nodeOfPanel(QStringLiteral("canvas"));
    if (!canvas) {
        mRoot.reset(fresh);
        return;
    }
    // A bottom/top dock spans the full width of the column that holds the
    // canvas. When the canvas sits in a horizontal row beside a side panel
    // (Tools | Canvas above Animation), splitting the CANVAS would put the
    // returning Animation under Canvas only; anchor the new vertical split at
    // the row containing Tools+Canvas instead, whose parent is already vertical.
    Node* anchor = canvas;
    const Qt::Orientation newAxis = isHorizontalSide(aFallback) ? Qt::Horizontal : Qt::Vertical;
    if (newAxis == Qt::Vertical) {
        while (Node* parent = parentOf(anchor)) {
            if (parent == mRoot.get())
                break; // the root's horizontal split is the window columns
            if (parent->orientation == newAxis)
                break;
            if (parent->orientation != Qt::Horizontal)
                break;
            anchor = parent;
        }
    }
    auto* canvasParent = parentOf(anchor);
    if (!canvasParent) {
        // The canvas IS the root. Move it out before it is adopted by the new
        // split, or mRoot.reset below would delete a node the split owns.
        std::unique_ptr<Node> canvasHolder;
        if (mRoot.get() == anchor)
            canvasHolder = std::move(mRoot);
        if (!canvasHolder) {
            mRoot.reset(fresh);
            return;
        }
        auto* split = makeSplit(isHorizontalSide(aFallback) ? Qt::Horizontal : Qt::Vertical);
        const int total = isHorizontalSide(aFallback) ? std::max(1, mViewport.width())
                                                      : std::max(1, mViewport.height());
        const int share = preferredExtent > 0
                              ? clampInt(preferredExtent, 1, total)
                              : std::max(1, total * kNewPanePercent / 100);
        if (isBeforeSide(aFallback)) {
            split->children.push_back(std::unique_ptr<Node>(fresh));
            split->children.push_back(std::move(canvasHolder));
            split->sizes = {share, std::max(0, total - share)};
        } else {
            split->children.push_back(std::move(canvasHolder));
            split->children.push_back(std::unique_ptr<Node>(fresh));
            split->sizes = {std::max(0, total - share), share};
        }
        mRoot.reset(split);
        return;
    }
    splitPanelAt(anchor, aItem->id(), aFallback, preferredExtent);
}

void DockLayout::insertPanelIntoTabGroup(Node* aGroup, const QString& aPanelId, int aIndex) {
    if (!aGroup || aGroup->kind != Node::Group)
        return;
    aGroup->tabs.removeAll(aPanelId);
    if (aIndex < 0 || aIndex > aGroup->tabs.size())
        aIndex = aGroup->tabs.size();
    aGroup->tabs.insert(aIndex, aPanelId);
    aGroup->active = aPanelId;
    aGroup->hidden = false;
    aGroup->collapsed = false;
    if (aGroup->area != DockArea::None)
        mLastArea.insert(aPanelId, aGroup->area);
    mLastGroupId.insert(aPanelId, aGroup->id);
}

void DockLayout::floatPanel(const QString& aPanelId) {
    auto* item = mPanelById.value(aPanelId);
    if (!item || item->isFixed() || item->isFloating())
        return;
    Node* group = nodeOfPanel(aPanelId);
    QRect content;
    if (group) {
        content = contentRect(group->id);
        mLastArea.insert(aPanelId, group->area);
        mLastGroupId.insert(aPanelId, group->id);
        group->tabs.removeAll(aPanelId);
        if (group->active == aPanelId) {
            if (group->tabs.isEmpty())
                group->active.clear();
            else
                group->active = group->tabs.first();
        }
        if (group->tabs.isEmpty())
            removeNodeFromParent(group);
        else
            pruneEmptyGroups();
    }
    if (content.isEmpty()) {
        const QSize hint = item->spec().floatSize;
        content = QRect(mDragPos, hint);
    }
    // The window's first position is the host's decision: the last docked
    // content is a HOST-local rectangle, and only DockHost can map it to the
    // screen. A saved floatGeometry (screen coordinates) is reused as-is.
    item->setLastDockedContent(content);
    item->setState(true, true, true, false, mLastArea.value(aPanelId, item->spec().homeArea),
                   QString());
    emit floatingChanged(aPanelId, true);
    rebuildViewObjects();
    relayout();
    emit structureChanged();
    emit panelStateChanged(aPanelId);
    emit areaStatesChanged();
}

void DockLayout::dockPanel(const QString& aPanelId) {
    auto* item = mPanelById.value(aPanelId);
    if (!item || !item->isFloating())
        return;
    item->setState(item->isVisible(), false, item->isActive(), false,
                   mLastArea.value(aPanelId, item->spec().homeArea), QString());
    emit floatingChanged(aPanelId, false);
    ensurePanelInLayout(item, mLastArea.value(aPanelId, item->spec().homeArea));
    rebuildViewObjects();
    relayout();
    emit structureChanged();
    emit panelStateChanged(aPanelId);
    emit areaStatesChanged();
    emit focusRequested(aPanelId);
}

void DockLayout::movePanelToTab(const QString& aPanelId, const QString& aGroupId, int aIndex) {
    auto* item = mPanelById.value(aPanelId);
    Node* target = groupNode(aGroupId);
    if (!item || item->isFixed() || !target || target->kind != Node::Group)
        return;
    // The canvas is a leaf but not a tab host.
    if (target->tabs.contains(QStringLiteral("canvas")))
        return;
    if (target->tabs.size() == 1 && target->tabs.first() == aPanelId)
        return;

    const bool wasFloating = item->isFloating();
    Node* source = nodeOfPanel(aPanelId);
    if (source && source != target) {
        mLastArea.insert(aPanelId, source->area);
        mLastGroupId.insert(aPanelId, source->id);
        source->tabs.removeAll(aPanelId);
        if (source->active == aPanelId)
            source->active = source->tabs.isEmpty() ? QString() : source->tabs.first();
        if (source->tabs.isEmpty())
            removeNodeFromParent(source);
    } else if (!source && !wasFloating) {
        // closed: nothing to remove
    }
    int index = aIndex;
    if (source == target) {
        const int current = target->tabs.indexOf(aPanelId);
        target->tabs.removeAll(aPanelId);
        if (index > current && index > 0)
            --index;
    }
    insertPanelIntoTabGroup(target, aPanelId, index);
    if (wasFloating) {
        item->setState(true, false, true, false, target->area, target->id);
        emit floatingChanged(aPanelId, false);
    }
    target->active = aPanelId;
    pruneEmptyGroups();
    relayout();
    emit structureChanged();
    emit panelStateChanged(aPanelId);
    emit areaStatesChanged();
    emit focusRequested(aPanelId);
}

void DockLayout::splitPanel(const QString& aPanelId, const QString& aGroupId, int aArea) {
    auto* item = mPanelById.value(aPanelId);
    Node* target = groupNode(aGroupId);
    const DockArea side = DockArea(aArea);
    if (!item || item->isFixed() || !target || target->kind != Node::Group)
        return;
    if (side == DockArea::None)
        return;
    if (target->tabs.size() == 1 && target->tabs.first() == aPanelId)
        return;

    const bool wasFloating = item->isFloating();
    Node* source = nodeOfPanel(aPanelId);
    if (source) {
        mLastArea.insert(aPanelId, source->area);
        mLastGroupId.insert(aPanelId, source->id);
        source->tabs.removeAll(aPanelId);
        if (source->active == aPanelId)
            source->active = source->tabs.isEmpty() ? QString() : source->tabs.first();
        if (source != target && source->tabs.isEmpty()) {
            removeNodeFromParent(source);
            // target may have been pruned with it only when it is the same
            // subtree; a distinct empty source cannot contain the target.
            target = groupNode(aGroupId);
            if (!target)
                return;
        } else {
            pruneEmptyGroups();
            target = groupNode(aGroupId);
            if (!target)
                return;
        }
    }
    if (wasFloating) {
        item->setState(true, false, true, false, side, QString());
        emit floatingChanged(aPanelId, false);
    }
    if (!wasFloating)
        rebuildViewObjects();
    // Removing the source can collapse a split and change the target's
    // parent axis; splitPanelAt's budget must come from the CURRENT rectangles.
    updateComputedGeometry();
    splitPanelAt(target, aPanelId, side);
    rebuildViewObjects();
    relayout();
    emit structureChanged();
    emit panelStateChanged(aPanelId);
    emit areaStatesChanged();
    emit focusRequested(aPanelId);
}

void DockLayout::splitPanelAt(Node* aTarget, const QString& aPanelId, DockArea aSide,
                              int aPreferredExtent) {
    if (!aTarget)
        return;
    auto* fresh = makeGroup(aPanelId);
    mLastArea.insert(aPanelId, aSide);
    mLastGroupId.insert(aPanelId, fresh->id);
    const Qt::Orientation orientation = isHorizontalSide(aSide) ? Qt::Horizontal : Qt::Vertical;
    const bool before = isBeforeSide(aSide);

    Node* parent = parentOf(aTarget);
    if (parent && parent->orientation == orientation) {
        int index = -1;
        for (int i = 0; i < int(parent->children.size()); ++i) {
            if (parent->children.at(i).get() == aTarget) { index = i; break; }
        }
        if (index >= 0) {
            // computedMain is the pane's CURRENT size along this split's axis.
            // The stored pref can be stale (the flexible pane's share is added
            // at layout time), and the preview is computed from the current
            // rectangle, so using the pref made the drop narrower/wider than
            // the rectangle the user saw.
            int total = aTarget->computedMain;
            if (total <= 0 && index < parent->sizes.size())
                total = parent->sizes.at(index);
            if (total <= 0)
                total = parent->orientation == Qt::Horizontal ? mViewport.width()
                                                              : mViewport.height();
            const int targetMin = parent->orientation == Qt::Horizontal ? aTarget->minW
                                                                       : aTarget->minH;
            const int freshMin = parent->orientation == Qt::Horizontal ? fresh->minW
                                                                      : fresh->minH;
            int newSize = 0;
            if (aPreferredExtent > 0) {
                newSize = clampInt(aPreferredExtent, freshMin,
                                   std::max(freshMin, total - targetMin));
            } else {
                newSize = std::max(total / 2, freshMin);
                newSize = std::min(newSize, std::max(0, total - targetMin));
                if (newSize <= 0)
                    newSize = std::max(0, total / 2);
            }
            const int first = std::max(0, total - newSize);
            const int second = newSize;
            parent->sizes[index] = first;
            const int insertAt = before ? index : index + 1;
            parent->children.insert(parent->children.begin() + insertAt, std::unique_ptr<Node>(fresh));
            parent->sizes.insert(insertAt, second);
            parent->active = QString();
            return;
        }
    }

    // The parent splits on a DIFFERENT axis (a horizontal split inside a
    // vertical one, or the reverse): the budget is the target's extent along
    // the NEW axis, not the parent's stored size for it. Using the parent's
    // value sized the fresh pane from the target's height when splitting the
    // canvas sideways, so a 360px preview landed as its 200px minimum.
    int total = orientation == Qt::Horizontal ? aTarget->rect.width()
                                              : aTarget->rect.height();
    if (total <= 0)
        total = orientation == Qt::Horizontal ? mViewport.width() : mViewport.height();
    const int targetMin = orientation == Qt::Horizontal ? aTarget->minW : aTarget->minH;
    const int freshMin = orientation == Qt::Horizontal ? fresh->minW : fresh->minH;
    int first = 0;
    if (aPreferredExtent > 0) {
        first = clampInt(aPreferredExtent, freshMin, std::max(freshMin, total - targetMin));
    } else {
        first = std::max(total / 2, freshMin);
        first = std::min(first, std::max(0, total - targetMin));
        if (first <= 0)
            first = std::max(0, total / 2);
    }
    int second = std::max(0, total - first);
    if (first == 0 && second == 0) {
        first = 1;
        second = 1;
    }

    auto* split = makeSplit(orientation);
    std::unique_ptr<Node> targetHolder;
    if (parent) {
        for (int i = 0; i < int(parent->children.size()); ++i) {
            if (parent->children.at(i).get() == aTarget) {
                targetHolder = std::move(parent->children[i]);
                parent->children[i] = std::unique_ptr<Node>(split);
                // The parent splits on the other axis: its size for this child
                // is a size along ITS axis, not `total` (the new axis' budget).
                break;
            }
        }
    } else {
        targetHolder = std::move(mRoot);
        mRoot.reset(split);
    }
    if (!targetHolder)
        return;
    if (before) {
        split->children.push_back(std::unique_ptr<Node>(fresh));
        split->children.push_back(std::move(targetHolder));
        split->sizes = {first, second};
    } else {
        split->children.push_back(std::move(targetHolder));
        split->children.push_back(std::unique_ptr<Node>(fresh));
        split->sizes = {second, first};
    }
}

void DockLayout::removeNodeFromParent(Node* aNode) {
    if (!aNode)
        return;
    if (mRoot.get() == aNode) {
        mRoot.reset();
        return;
    }
    Node* parent = parentOf(aNode);
    if (!parent)
        return;
    int index = -1;
    for (int i = 0; i < int(parent->children.size()); ++i) {
        if (parent->children.at(i).get() == aNode) { index = i; break; }
    }
    if (index < 0)
        return;
    parent->children.erase(parent->children.begin() + index);
    if (index < parent->sizes.size())
        parent->sizes.removeAt(index);
    pruneEmptyGroups();
}

void DockLayout::detachPanelFromTree(const QString& aPanelId) {
    Node* group = nodeOfPanel(aPanelId);
    if (!group)
        return;
    group->tabs.removeAll(aPanelId);
    if (group->active == aPanelId)
        group->active = group->tabs.isEmpty() ? QString() : group->tabs.first();
    if (group->tabs.isEmpty())
        removeNodeFromParent(group);
    else
        pruneEmptyGroups();
}

void DockLayout::pruneEmptyGroups() {
    std::function<std::unique_ptr<Node>(std::unique_ptr<Node>)> prune =
        [&](std::unique_ptr<Node> aNode) -> std::unique_ptr<Node> {
        if (!aNode)
            return nullptr;
        if (aNode->kind == Node::Group) {
            if (aNode->tabs.isEmpty())
                return nullptr;
            return aNode;
        }
        std::vector<std::unique_ptr<Node>> kept;
        QVector<int> keptSizes;
        for (int i = 0; i < int(aNode->children.size()); ++i) {
            auto child = prune(std::move(aNode->children[i]));
            if (!child)
                continue;
            const int size = i < aNode->sizes.size() ? aNode->sizes.at(i) : child->computedMain;
            kept.push_back(std::move(child));
            keptSizes.push_back(size);
        }
        if (kept.empty())
            return nullptr;
        if (kept.size() == 1)
            return std::move(kept.front());
        aNode->children = std::move(kept);
        aNode->sizes = keptSizes;
        return aNode;
    };
    mRoot = prune(std::move(mRoot));

    // Rebuild indices after the pointers moved.
    rebuildViewObjects();
}

// ===========================================================================
// Slots
// ===========================================================================
void DockLayout::toggleArea(int aArea) {
    const DockArea area = DockArea(aArea);
    if (area == DockArea::None)
        return;
    QVector<Node*> groups;
    for (Node* node : mGroupOrder) {
        if (node->area == area && !node->tabs.contains(QStringLiteral("canvas")))
            groups.push_back(node);
    }
    const bool checked = areaChecked(area);
    if (checked) {
        for (Node* group : groups) {
            if (group->hasContent()) {
                group->hidden = true;
                mLastArea.insert(group->tabs.first(), area);
            }
        }
    } else {
        for (Node* group : groups) {
            if (group->hidden || group->collapsed) {
                group->hidden = false;
                group->collapsed = false;
            }
        }
        // Panels closed individually while the slot was up come back too, the
        // way the QDockWidget slot toggle showed every dock in the area.
        QStringList closed;
        for (DockPanelItem* item : mPanels) {
            if (item->isFixed() || item->isFloating())
                continue;
            if (nodeOfPanel(item->id()))
                continue;
            if (mLastArea.value(item->id(), item->spec().homeArea) == area)
                closed.push_back(item->id());
        }
        for (const QString& id : closed)
            ensurePanelInLayout(mPanelById.value(id), area);
    }
    rebuildViewObjects();
    relayout();
    emit structureChanged();
    emit areaStatesChanged();
    emit layoutChanged();
}

// ===========================================================================
// Tab geometry and tab dragging
// ===========================================================================
void DockLayout::setTabGeometry(const QString& aPanelId, int aX, int aWidth) {
    if (auto* item = mPanelById.value(aPanelId))
        item->setTabGeometry(aX, aWidth);
}

int DockLayout::tabIndexAt(const Node* aGroup, int aX) const {
    for (int i = 0; i < aGroup->tabs.size(); ++i) {
        auto* item = mPanelById.value(aGroup->tabs.at(i));
        if (!item)
            continue;
        const int x = item->tabX();
        const int width = item->tabWidth() > 0 ? item->tabWidth() : 120;
        if (aX < x + width / 2)
            return i;
    }
    return aGroup->tabs.size();
}

DockLayout::Node* DockLayout::groupAt(int aX, int aY) const {
    for (Node* node : mGroupOrder) {
        if (!node->rect.contains(aX, aY))
            continue;
        if (!node->hasContent())
            continue;
        return node;
    }
    return nullptr;
}

void DockLayout::resolveDrop(int aX, int aY) {
    DropTarget target;
    if (!mRoot) {
        mDrop = target;
        return;
    }
    if (aX < 0 || aY < 0 || aX >= mViewport.width() || aY >= mViewport.height()) {
        target.kind = DropKind::Outside;
        target.rect = QRect(aX, aY, 1, 1);
        mDrop = target;
        return;
    }
    Node* group = groupAt(aX, aY);
    if (!group) {
        mDrop = target;
        return;
    }
    const bool canvas = group->tabs.contains(QStringLiteral("canvas"));
    const QString sourceGroup = nodeOfPanel(mDragPanel) ? nodeOfPanel(mDragPanel)->id : QString();
    if (group->id == sourceGroup && group->tabs.size() == 1) {
        mDrop = DropTarget();
        return;
    }
    const QRect rect = group->rect;
    const QRect content = contentRect(group->id);
    const int strip = group->strip;

    if (!canvas && strip > 0 && aY < rect.top() + strip) {
        target.kind = DropKind::Tab;
        target.groupId = group->id;
        target.area = group->area;
        target.index = tabIndexAt(group, aX);
        target.rect = rect;
        mDrop = target;
        return;
    }

    int bandX = std::max(1, content.width() * kMiddlePercent / 100);
    int bandY = std::max(1, content.height() * kMiddlePercent / 100);
    const bool middle = aX >= content.left() + bandX && aX <= content.right() - bandX
                        && aY >= content.top() + bandY && aY <= content.bottom() - bandY;

    if (canvas) {
        if (middle) {
            mDrop = target;
            return;
        }
    } else if (middle || group->tabs.size() > 1 || sourceGroup == group->id) {
        target.kind = DropKind::Tab;
        target.groupId = group->id;
        target.area = group->area;
        target.index = group->tabs.size();
        target.rect = rect;
        mDrop = target;
        return;
    }

    // Nearest edge of the content rectangle decides the split.
    const int dxLeft = aX - content.left();
    const int dxRight = content.right() - aX;
    const int dyTop = aY - content.top();
    const int dyBottom = content.bottom() - aY;
    const int best = std::min(std::min(dxLeft, dxRight), std::min(dyTop, dyBottom));
    DockArea side;
    if (best == dxLeft)
        side = DockArea::Left;
    else if (best == dxRight)
        side = DockArea::Right;
    else if (best == dyTop)
        side = DockArea::Top;
    else
        side = DockArea::Bottom;

    // Two halves of a small group would both be under the minimum; the whole
    // group is then the only sensible target.
    const bool horiz = isHorizontalSide(side);
    const int extent = horiz ? content.width() : content.height();
    const int minExtent = horiz ? dockMetrics::kMinWidth / 2 : dockMetrics::kMinHeight / 2;
    if (extent / 2 < minExtent) {
        target.kind = DropKind::Tab;
        target.groupId = group->id;
        target.area = group->area;
        target.index = group->tabs.size();
        target.rect = rect;
        mDrop = target;
        return;
    }

    target.kind = DropKind::Split;
    target.area = side;
    target.groupId = group->id;
    if (horiz) {
        const int half = content.width() / 2;
        target.rect = side == DockArea::Left
                          ? QRect(content.left(), content.top(), half, content.height())
                          : QRect(content.left() + half, content.top(), content.width() - half,
                                  content.height());
    } else {
        const int half = content.height() / 2;
        target.rect = side == DockArea::Top
                          ? QRect(content.left(), content.top(), content.width(), half)
                          : QRect(content.left(), content.top() + half, content.width(),
                                  content.height() - half);
    }
    mDrop = target;
}

void DockLayout::beginDrag(const QString& aPanelId, int aX, int aY) {
    auto* item = mPanelById.value(aPanelId);
    if (!item || item->isFixed())
        return;
    mDragPanel = aPanelId;
    mDragPos = QPoint(aX, aY);
    mDragging = true;
    mDrop = DropTarget();
    resolveDrop(aX, aY);
    emit dragChanged();
    emit dragPositionChanged();
    emit dropChanged();
}

void DockLayout::updateDrag(int aX, int aY) {
    if (!mDragging)
        return;
    mDragPos = QPoint(aX, aY);
    const DropTarget previous = mDrop;
    resolveDrop(aX, aY);
    emit dragPositionChanged();
    if (!(previous == mDrop))
        emit dropChanged();
}

void DockLayout::cancelDrag() {
    if (!mDragging)
        return;
    mDragging = false;
    mDragPanel.clear();
    mDrop = DropTarget();
    emit dragChanged();
    emit dropChanged();
}

bool DockLayout::endDrag(int aX, int aY) {
    if (!mDragging)
        return false;
    mDragPos = QPoint(aX, aY);
    resolveDrop(aX, aY);
    const QString panelId = mDragPanel;
    const DropTarget target = mDrop;
    mDragging = false;
    mDragPanel.clear();
    mDrop = DropTarget();
    emit dragChanged();
    emit dropChanged();
    if (panelId.isEmpty())
        return false;

    if (target.kind == DropKind::Outside) {
        floatPanel(panelId);
        return true;
    }
    if (target.kind == DropKind::Tab) {
        movePanelToTab(panelId, target.groupId, target.index);
        return true;
    }
    if (target.kind == DropKind::Split) {
        splitPanel(panelId, target.groupId, int(target.area));
        return true;
    }
    return false;
}

// ===========================================================================
// Sash dragging
// ===========================================================================
void DockLayout::beginSashDrag(const QString& aSplitId, int aBoundary, int aPosition) {
    Node* split = splitNode(aSplitId);
    if (!split || aBoundary < 0 || aBoundary + 1 >= int(split->children.size()))
        return;
    mSashSplit = aSplitId;
    mSashBoundary = aBoundary;
    mSashStartPos = aPosition;
    mSashDragging = true;
    mSashStartSizes.clear();
    split->sizes.clear();
    for (const auto& child : split->children) {
        split->sizes.push_back(child->computedMain);
        mSashStartSizes.push_back(child->computedMain);
    }
}

void DockLayout::dragSashTo(int aPosition) {
    if (!mSashDragging)
        return;
    Node* split = splitNode(mSashSplit);
    if (!split || mSashBoundary + 1 >= int(split->children.size())
        || mSashStartSizes.size() != int(split->children.size()))
        return;
    Node* before = split->children.at(mSashBoundary).get();
    Node* after = split->children.at(mSashBoundary + 1).get();
    const int delta = aPosition - mSashStartPos;
    const int total = mSashStartSizes.at(mSashBoundary) + mSashStartSizes.at(mSashBoundary + 1);
    int first = mSashStartSizes.at(mSashBoundary) + delta;
    int second = mSashStartSizes.at(mSashBoundary + 1) - delta;

    const bool horiz = split->orientation == Qt::Horizontal;
    const int beforeMin = horiz ? before->minW : before->minH;
    const int afterMin = horiz ? after->minW : after->minH;
    const bool canvasBefore = containsCanvas(before);
    const bool canvasAfter = containsCanvas(after);

    // Dragging a pane past half its minimum folds it away; dragging back past
    // that point unfolds it. The canvas never folds, and neither does a pane
    // the slot toggle hid (its size is zero for a different reason).
    const int beforeFold = std::max(beforeMin / 2, 20);
    const int afterFold = std::max(afterMin / 2, 20);
    if (!canvasBefore && !before->hidden) {
        if (first < beforeFold) {
            if (!before->collapsed)
                collapseSubtree(before, true);
            first = 0;
            second = total;
        } else if (before->collapsed) {
            collapseSubtree(before, false);
            first = std::max(first, beforeMin);
            second = std::max(0, total - first);
        }
    }
    if (!canvasAfter && !after->hidden) {
        if (second < afterFold) {
            if (!after->collapsed)
                collapseSubtree(after, true);
            second = 0;
            first = total;
        } else if (after->collapsed) {
            collapseSubtree(after, false);
            second = std::max(second, afterMin);
            first = std::max(0, total - second);
        }
    }
    if (!before->collapsed && !before->hidden)
        first = std::max(first, beforeMin);
    if (!after->collapsed && !after->hidden)
        second = std::max(second, afterMin);
    if (first <= 0 && second <= 0)
        return;
    split->sizes[mSashBoundary] = std::max(0, first);
    split->sizes[mSashBoundary + 1] = std::max(0, second);
    relayout();
}

void DockLayout::endSashDrag() {
    mSashDragging = false;
    mSashSplit.clear();
    mSashStartSizes.clear();
}

// ===========================================================================
// Persistence
// ===========================================================================
QJsonValue DockLayout::nodeToJson(const Node* aNode) const {
    QJsonObject object;
    if (aNode->kind == Node::Group) {
        object.insert(QStringLiteral("kind"), QStringLiteral("group"));
        QJsonArray tabs;
        for (const QString& id : aNode->tabs)
            tabs.push_back(id);
        object.insert(QStringLiteral("tabs"), tabs);
        object.insert(QStringLiteral("active"), aNode->active);
        if (aNode->collapsed)
            object.insert(QStringLiteral("collapsed"), true);
        if (aNode->hidden)
            object.insert(QStringLiteral("hidden"), true);
        return object;
    }
    object.insert(QStringLiteral("kind"), QStringLiteral("split"));
    object.insert(QStringLiteral("orientation"),
                  aNode->orientation == Qt::Horizontal ? QStringLiteral("horizontal")
                                                       : QStringLiteral("vertical"));
    QJsonArray sizes;
    for (int size : aNode->sizes)
        sizes.push_back(size);
    object.insert(QStringLiteral("sizes"), sizes);
    QJsonArray children;
    for (const auto& child : aNode->children)
        children.push_back(nodeToJson(child.get()));
    object.insert(QStringLiteral("children"), children);
    return object;
}

QJsonObject DockLayout::saveState() const {
    QJsonObject root;
    root.insert(QStringLiteral("version"), 2);
    if (mRoot)
        root.insert(QStringLiteral("tree"), nodeToJson(mRoot.get()));

    QJsonArray floating;
    QJsonArray closed;
    for (DockPanelItem* item : mPanels) {
        if (item->isFloating()) {
            QJsonObject entry;
            entry.insert(QStringLiteral("id"), item->id());
            // A hostless float (the model driven from a test) has no screen
            // geometry yet; its spec still gives the restored document a size.
            const QRect rect = item->floatGeometry().isValid()
                                   ? item->floatGeometry()
                                   : QRect(QPoint(0, 0), item->spec().floatSize);
            entry.insert(QStringLiteral("x"), rect.x());
            entry.insert(QStringLiteral("y"), rect.y());
            entry.insert(QStringLiteral("width"), rect.width());
            entry.insert(QStringLiteral("height"), rect.height());
            floating.push_back(entry);
        } else if (!nodeOfPanel(item->id()) && !item->isFixed()) {
            QJsonObject entry;
            entry.insert(QStringLiteral("id"), item->id());
            entry.insert(QStringLiteral("area"), int(mLastArea.value(item->id(), item->spec().homeArea)));
            closed.push_back(entry);
        }
    }
    root.insert(QStringLiteral("floating"), floating);
    root.insert(QStringLiteral("closed"), closed);
    return root;
}

std::unique_ptr<DockLayout::Node> DockLayout::nodeFromJson(const QJsonValue& aValue,
                                                           QStringList* aSeen,
                                                           QString* aError) {
    if (!aValue.isObject()) {
        if (aError)
            *aError = QStringLiteral("a layout node is not an object");
        return nullptr;
    }
    const QJsonObject object = aValue.toObject();
    const QString kind = object.value(QStringLiteral("kind")).toString();
    if (kind == QStringLiteral("group")) {
        auto* node = new Node();
        node->kind = Node::Group;
        node->id = QStringLiteral("g%1").arg(mNextGroupId++);
        const QJsonArray tabs = object.value(QStringLiteral("tabs")).toArray();
        for (const QJsonValue& value : tabs) {
            const QString id = value.toString();
            if (!mPanelById.contains(id) || aSeen->contains(id)) {
                if (!mPanelById.contains(id))
                    continue; // a panel this build does not have
                if (aError)
                    *aError = QStringLiteral("panel '%1' appears twice").arg(id);
                delete node;
                return nullptr;
            }
            aSeen->push_back(id);
            node->tabs.push_back(id);
        }
        if (node->tabs.isEmpty()) {
            delete node;
            return nullptr;
        }
        const bool canvas = node->tabs.contains(QStringLiteral("canvas"));
        if (canvas && node->tabs.size() > 1) {
            if (aError)
                *aError = QStringLiteral("the canvas is in a tab group");
            delete node;
            return nullptr;
        }
        node->active = object.value(QStringLiteral("active")).toString();
        if (!node->tabs.contains(node->active))
            node->active = node->tabs.first();
        node->collapsed = object.value(QStringLiteral("collapsed")).toBool(false);
        node->hidden = object.value(QStringLiteral("hidden")).toBool(false);
        return std::unique_ptr<Node>(node);
    }
    if (kind == QStringLiteral("split")) {
        auto* node = new Node();
        node->kind = Node::Split;
        node->id = QStringLiteral("s%1").arg(mNextSplitId++);
        node->orientation = object.value(QStringLiteral("orientation")).toString()
                                    == QStringLiteral("vertical")
                                ? Qt::Vertical
                                : Qt::Horizontal;
        const QJsonArray children = object.value(QStringLiteral("children")).toArray();
        const QJsonArray sizes = object.value(QStringLiteral("sizes")).toArray();
        for (int i = 0; i < children.size(); ++i) {
            auto child = nodeFromJson(children.at(i), aSeen, aError);
            if (!child) {
                if (aError && !aError->isEmpty()) {
                    delete node;
                    return nullptr;
                }
                continue; // a pruned empty group
            }
            node->children.push_back(std::move(child));
            node->sizes.push_back(i < sizes.size() ? sizes.at(i).toInt(0) : 0);
        }
        if (node->children.empty()) {
            delete node;
            return nullptr;
        }
        return std::unique_ptr<Node>(node);
    }
    if (aError)
        *aError = QStringLiteral("unknown layout node kind");
    return nullptr;
}

bool DockLayout::restoreState(const QJsonObject& aState, QString* aError) {
    if (aError)
        aError->clear();
    if (!aState.contains(QStringLiteral("version"))) {
        if (aState.contains(QStringLiteral("areas")))
            return restoreLegacyState(aState, aError);
        if (aError)
            *aError = QStringLiteral("the layout has no version");
        return false;
    }
    const int version = aState.value(QStringLiteral("version")).toInt(-1);
    if (version != 1 && version != 2) {
        if (aError)
            *aError = QStringLiteral("unknown layout version %1").arg(version);
        return false;
    }
    const QJsonValue tree = aState.value(QStringLiteral("tree"));
    if (tree.isUndefined()) {
        if (aError)
            *aError = QStringLiteral("the layout has no tree");
        return false;
    }
    // Version 1 was saved by an in-development default that put Tools full height
    // beside a centre-only Animation. Its first user launch would write that tree,
    // keeping the regression forever even after the default was fixed. Recognise
    // that exact template and rebuild the corrected default; genuinely custom v1
    // trees are still restored below.
    if (version == 1) {
        const QJsonObject oldTree = tree.toObject();
        const QJsonArray children = oldTree.value(QStringLiteral("children")).toArray();
        auto tabsOf = [](const QJsonValue& value) {
            return value.toObject().value(QStringLiteral("tabs")).toArray();
        };
        auto groupHasOnly = [&](const QJsonValue& value, const QString& id) {
            const QJsonObject object = value.toObject();
            return object.value(QStringLiteral("kind")).toString() == QStringLiteral("group")
                && object.value(QStringLiteral("tabs")).toArray().size() == 1
                && object.value(QStringLiteral("tabs")).toArray().first().toString() == id;
        };
        const QJsonObject middle = children.size() > 1 ? children.at(1).toObject() : QJsonObject();
        const QJsonArray middleChildren = middle.value(QStringLiteral("children")).toArray();
        const bool matchesOldDefault =
            oldTree.value(QStringLiteral("kind")).toString() == QStringLiteral("split")
            && oldTree.value(QStringLiteral("orientation")).toString() == QStringLiteral("horizontal")
            && children.size() == 3
            && groupHasOnly(children.at(0), QStringLiteral("tools"))
            && middle.value(QStringLiteral("kind")).toString() == QStringLiteral("split")
            && middle.value(QStringLiteral("orientation")).toString() == QStringLiteral("vertical")
            && middleChildren.size() == 2
            && groupHasOnly(middleChildren.at(0), QStringLiteral("canvas"))
            && groupHasOnly(middleChildren.at(1), QStringLiteral("animation"))
            && children.at(2).toObject().value(QStringLiteral("kind")).toString() == QStringLiteral("group")
            && tabsOf(children.at(2)).contains(QJsonValue(QStringLiteral("properties")));
        if (matchesOldDefault) {
            buildDefaultLayout();
            return true;
        }
    }

    // Build into locals first: a rejected state must leave the live layout alone.
    const int savedNextGroup = mNextGroupId;
    const int savedNextSplit = mNextSplitId;
    QStringList seen;
    QString error;
    std::unique_ptr<Node> root = nodeFromJson(tree, &seen, &error);
    if (!root) {
        mNextGroupId = savedNextGroup;
        mNextSplitId = savedNextSplit;
        if (aError)
            *aError = error.isEmpty() ? QStringLiteral("the layout tree is invalid") : error;
        return false;
    }
    // The canvas is the fixed centre of every state this version writes.
    if (!seen.contains(QStringLiteral("canvas"))) {
        mNextGroupId = savedNextGroup;
        mNextSplitId = savedNextSplit;
        if (aError)
            *aError = QStringLiteral("the layout tree has no canvas");
        return false;
    }

    // Remembered group ids and areas belong to the layout being replaced. The
    // ids are renumbered below, so a stale "g5" could name a different group;
    // reset them and let the restored tree (or each panel's home) answer.
    mLastGroupId.clear();
    mLastArea.clear();
    for (DockPanelItem* item : mPanels)
        mLastArea.insert(item->id(), item->spec().homeArea);

    // Prune and normalize. Node ids from the file are discarded; the model
    // generates its own, and nothing outside the layout depends on them.
    mRoot = std::move(root);
    {
        std::function<void(Node*)> renumber = [&](Node* aNode) {
            if (aNode->kind == Node::Group) {
                aNode->id = QStringLiteral("g%1").arg(mNextGroupId++);
                if (aNode->tabs.contains(QStringLiteral("canvas")))
                    aNode->hidden = false;
                return;
            }
            aNode->id = QStringLiteral("s%1").arg(mNextSplitId++);
            for (const auto& child : aNode->children)
                renumber(child.get());
        };
        renumber(mRoot.get());
    }
    pruneEmptyGroups();
    if (!mRoot) {
        mNextGroupId = savedNextGroup;
        mNextSplitId = savedNextSplit;
        if (aError)
            *aError = QStringLiteral("the layout has no panes");
        return false;
    }

    rebuildViewObjects();

    // Floating panels and individually closed panels are NOT in the tree the
    // state saved (that is the invariant saveState writes); a hand-edited file
    // that puts one in both places loses the tree entry.
    const QJsonArray floatingArray = aState.value(QStringLiteral("floating")).toArray();
    const QJsonArray closedArray = aState.value(QStringLiteral("closed")).toArray();
    QSet<QString> floatingIds;
    QSet<QString> closedIds;
    for (const QJsonValue& value : floatingArray) {
        const QString id = value.toObject().value(QStringLiteral("id")).toString();
        if (mPanelById.contains(id) && !mPanelById.value(id)->isFixed())
            floatingIds.insert(id);
    }
    for (const QJsonValue& value : closedArray) {
        const QString id = value.toObject().value(QStringLiteral("id")).toString();
        if (mPanelById.contains(id) && !mPanelById.value(id)->isFixed())
            closedIds.insert(id);
    }
    for (const QString& id : floatingIds) {
        if (closedIds.contains(id))
            continue;
        detachPanelFromTree(id);
    }
    for (const QString& id : closedIds)
        detachPanelFromTree(id);
    pruneEmptyGroups();
    rebuildViewObjects();

    for (DockPanelItem* item : mPanels) {
        if (!item->isFloating())
            continue;
        item->setState(false, false, false, false, item->spec().homeArea, QString());
    }
    for (const QJsonValue& value : floatingArray) {
        const QJsonObject entry = value.toObject();
        const QString id = entry.value(QStringLiteral("id")).toString();
        if (!floatingIds.contains(id) || closedIds.contains(id))
            continue;
        auto* item = mPanelById.value(id);
        const QRect rect(entry.value(QStringLiteral("x")).toInt(0),
                         entry.value(QStringLiteral("y")).toInt(0),
                         std::max(1, entry.value(QStringLiteral("width")).toInt(320)),
                         std::max(1, entry.value(QStringLiteral("height")).toInt(360)));
        item->setFloatGeometry(rect);
        item->setState(true, true, true, false, item->spec().homeArea, QString());
        emit floatingChanged(item->id(), true);
    }
    for (const QJsonValue& value : closedArray) {
        const QJsonObject entry = value.toObject();
        const QString id = entry.value(QStringLiteral("id")).toString();
        if (!closedIds.contains(id) || !mPanelById.contains(id))
            continue;
        auto* item = mPanelById.value(id);
        const DockArea area = DockArea(entry.value(QStringLiteral("area")).toInt(0));
        mLastArea.insert(id, area);
        item->setState(false, false, false, false, area, QString());
    }

    // Panels this state does not mention open where they belong.
    for (DockPanelItem* item : mPanels) {
        if (item->isFixed() || item->isFloating() || nodeOfPanel(item->id()))
            continue;
        if (closedIds.contains(item->id()))
            continue;
        ensurePanelInLayout(item, mLastArea.value(item->id(), item->spec().homeArea));
    }

    rebuildViewObjects();
    relayout();
    emit structureChanged();
    emit areaStatesChanged();
    return true;
}

bool DockLayout::restoreLegacyState(const QJsonObject& aState, QString* aError) {
    const QJsonObject areas = aState.value(QStringLiteral("areas")).toObject();
    if (areas.isEmpty()) {
        if (aError)
            *aError = QStringLiteral("the legacy layout has no areas");
        return false;
    }
    buildDefaultLayout();
    // Empty every group, then refill from the area lists; this keeps the
    // default canvas split and replaces the docked panels exactly.
    for (Node* group : mGroupOrder) {
        if (group->tabs.contains(QStringLiteral("canvas")))
            continue;
        group->tabs.clear();
        group->active.clear();
    }
    pruneEmptyGroups();
    rebuildViewObjects();
    struct AreaKey {
        const char* name;
        DockArea area;
    };
    static const AreaKey keys[] = {
        {"left", DockArea::Left}, {"right", DockArea::Right},
        {"bottom", DockArea::Bottom}, {"top", DockArea::Top},
    };
    for (const AreaKey& key : keys) {
        const QJsonArray list = areas.value(QString::fromLatin1(key.name)).toArray();
        for (const QJsonValue& value : list) {
            auto* item = mPanelById.value(value.toString());
            if (!item || item->isFixed())
                continue;
            mLastArea.insert(item->id(), key.area);
            ensurePanelInLayout(item, key.area);
        }
    }
    rebuildViewObjects();
    relayout();
    emit structureChanged();
    emit areaStatesChanged();
    return true;
}

void DockLayout::setFloatGeometry(const QString& aPanelId, const QRect& aRect) {
    auto* item = mPanelById.value(aPanelId);
    if (!item || !aRect.isValid())
        return;
    item->setFloatGeometry(aRect);
    emit floatingGeometryChanged(aPanelId, aRect);
}

} // namespace gui
