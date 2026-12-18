#ifndef GUI_DOCKLAYOUT_H
#define GUI_DOCKLAYOUT_H

#include "gui/DockArea.h"
#include "gui/DockMetrics.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QRect>
#include <QSize>
#include <QStringList>
#include <QVariantList>
#include <QVector>

#include <memory>

namespace gui {

class DockLayout;
class DockGroupItem;

/**
 * What a dock host registers for one panel.
 *
 * The layout is widget-free on purpose: it is the model the QML dock scene and
 * the widget host both read, and the tests drive it without a window. The
 * content widget stays with DockHost; a spec only carries what the layout has
 * to know to size and order a pane.
 */
struct DockPanelSpec {
    QString id;
    QString title;
    int minWidth = dockMetrics::kMinWidth;
    /// Minimum for the CONTENT; the header strip is added on top.
    int minHeight = dockMetrics::kMinHeight;
    /// Where the panel opens when it is first shown, and where a slot toggle
    /// brings it back to after it was closed.
    DockArea homeArea = DockArea::Right;
    /// The canvas: never closable, never tabbed with anything, never moved.
    bool fixed = false;
    bool closable = true;
    QSize floatSize = QSize(320, 360);
};

/**
 * One panel's live state, as the QML scene reads it.
 *
 * The object outlives every layout change (panels are registered once), so a
 * tab delegate binds to `active`/`floating`/`collapsed` and keeps working when
 * the panel moves between groups. `groupId` is empty while closed or floating.
 */
class DockPanelItem: public QObject {
    Q_OBJECT
    Q_PROPERTY(QString id READ id CONSTANT)
    Q_PROPERTY(QString title READ title CONSTANT)
    Q_PROPERTY(bool visible READ isVisible NOTIFY changed)
    Q_PROPERTY(bool floating READ isFloating NOTIFY changed)
    Q_PROPERTY(bool active READ isActive NOTIFY changed)
    Q_PROPERTY(bool collapsed READ isCollapsed NOTIFY changed)
    Q_PROPERTY(bool fixed READ isFixed CONSTANT)
    Q_PROPERTY(bool closable READ isClosable CONSTANT)
    Q_PROPERTY(int area READ area NOTIFY changed)
    Q_PROPERTY(QString groupId READ groupId NOTIFY changed)
    Q_PROPERTY(int minWidth READ minWidth CONSTANT)
    Q_PROPERTY(int minHeight READ minHeight CONSTANT)
    // Where the QML tab delegate drew this panel's tab, in host coordinates.
    // The dock model uses it for drop insertion; it defaults to an even split of
    // the strip so a headless lay-out still answers.
    Q_PROPERTY(int tabX READ tabX NOTIFY tabGeometryChanged)
    Q_PROPERTY(int tabWidth READ tabWidth NOTIFY tabGeometryChanged)

public:
    DockPanelItem(const DockPanelSpec& aSpec, QObject* aParent);

    const DockPanelSpec& spec() const { return mSpec; }
    QString id() const { return mSpec.id; }
    QString title() const { return mSpec.title; }
    bool isFixed() const { return mSpec.fixed; }
    bool isClosable() const { return mSpec.closable; }
    int minWidth() const { return mSpec.minWidth; }
    int minHeight() const { return mSpec.minHeight; }

    bool isVisible() const { return mVisible; }
    bool isFloating() const { return mFloating; }
    bool isActive() const { return mActive; }
    bool isCollapsed() const { return mCollapsed; }
    int area() const { return int(mArea); }
    QString groupId() const { return mGroupId; }
    int tabX() const { return mTabX; }
    int tabWidth() const { return mTabWidth; }

    QRect floatGeometry() const { return mFloatGeometry; }
    QRect lastDockedContent() const { return mLastDockedContent; }

    void setState(bool aVisible, bool aFloating, bool aActive, bool aCollapsed,
                  DockArea aArea, const QString& aGroupId);
    void setTabGeometry(int aX, int aWidth);
    void setFloatGeometry(const QRect& aRect) { mFloatGeometry = aRect; }
    void setLastDockedContent(const QRect& aRect) { mLastDockedContent = aRect; }

signals:
    void changed();
    void tabGeometryChanged();

private:
    DockPanelSpec mSpec;
    bool mVisible = false;
    bool mFloating = false;
    bool mActive = false;
    bool mCollapsed = false;
    DockArea mArea = DockArea::None;
    QString mGroupId;
    int mTabX = 0;
    int mTabWidth = 0;
    QRect mFloatGeometry;
    QRect mLastDockedContent;
};

/**
 * One group of tabs, as the QML scene reads it.
 *
 * `rect` is the whole group including its 32px header; `content*` is what a
 * panel's native surface occupies. The canvas is a group with `chrome == false`
 * and no header.
 */
class DockGroupItem: public QObject {
    Q_OBJECT
    Q_PROPERTY(QString id READ id CONSTANT)
    Q_PROPERTY(QVariantList panels READ panels NOTIFY panelsChanged)
    Q_PROPERTY(int activeIndex READ activeIndex NOTIFY activeChanged)
    Q_PROPERTY(QString activeId READ activeId NOTIFY activeChanged)
    Q_PROPERTY(int x READ x NOTIFY geometryChanged)
    Q_PROPERTY(int y READ y NOTIFY geometryChanged)
    Q_PROPERTY(int width READ width NOTIFY geometryChanged)
    Q_PROPERTY(int height READ height NOTIFY geometryChanged)
    Q_PROPERTY(int contentX READ contentX NOTIFY geometryChanged)
    Q_PROPERTY(int contentY READ contentY NOTIFY geometryChanged)
    Q_PROPERTY(int contentWidth READ contentWidth NOTIFY geometryChanged)
    Q_PROPERTY(int contentHeight READ contentHeight NOTIFY geometryChanged)
    Q_PROPERTY(int tabStripHeight READ tabStripHeight NOTIFY geometryChanged)
    Q_PROPERTY(int area READ area NOTIFY geometryChanged)
    Q_PROPERTY(bool chrome READ chrome NOTIFY geometryChanged)
    Q_PROPERTY(bool collapsed READ collapsed NOTIFY geometryChanged)
    Q_PROPERTY(bool visible READ visible NOTIFY geometryChanged)

public:
    explicit DockGroupItem(QObject* aParent);

    QString id() const { return mId; }
    void setId(const QString& aId) { mId = aId; }
    QVariantList panels() const;
    int activeIndex() const { return mActiveIndex; }
    QString activeId() const { return mActiveId; }
    int x() const { return mRect.x(); }
    int y() const { return mRect.y(); }
    int width() const { return mRect.width(); }
    int height() const { return mRect.height(); }
    int contentX() const { return mContent.x(); }
    int contentY() const { return mContent.y(); }
    int contentWidth() const { return mContent.width(); }
    int contentHeight() const { return mContent.height(); }
    int tabStripHeight() const { return mStrip; }
    int area() const { return int(mArea); }
    bool chrome() const { return mChrome; }
    bool collapsed() const { return mCollapsed; }
    bool visible() const { return !mCollapsed && !mRect.isEmpty(); }

    QRect rect() const { return mRect; }
    QRect contentRect() const { return mContent; }

    void setPanels(const QVariantList& aPanels, const QString& aActiveId);
    void setGeometry(const QRect& aRect, const QRect& aContent, int aStrip,
                     DockArea aArea, bool aChrome, bool aCollapsed);

signals:
    void panelsChanged();
    void activeChanged();
    void geometryChanged();

private:
    QString mId;
    QVariantList mPanels;
    QString mActiveId;
    int mActiveIndex = -1;
    QRect mRect;
    QRect mContent;
    int mStrip = 0;
    DockArea mArea = DockArea::None;
    bool mChrome = true;
    bool mCollapsed = false;
};

/**
 * One resizable seam, as the QML scene reads it.
 *
 * `x/y/width/height` is the 12px hit band (the scene's MouseArea), and
 * `lineX/..` is the 1px hairline it draws. The band straddles the seam, so it
 * is painted above the native panel surfaces by the dock host's chrome layer.
 * A drag calls `dragTo` with the pointer's coordinate in host space; the model
 * keeps the pixel size the panes had when the press started, so a moving
 * relayout can never compound the delta.
 */
class DockSashItem: public QObject {
    Q_OBJECT
    Q_PROPERTY(int x READ x NOTIFY geometryChanged)
    Q_PROPERTY(int y READ y NOTIFY geometryChanged)
    Q_PROPERTY(int width READ width NOTIFY geometryChanged)
    Q_PROPERTY(int height READ height NOTIFY geometryChanged)
    Q_PROPERTY(int lineX READ lineX NOTIFY geometryChanged)
    Q_PROPERTY(int lineY READ lineY NOTIFY geometryChanged)
    Q_PROPERTY(int lineWidth READ lineWidth NOTIFY geometryChanged)
    Q_PROPERTY(int lineHeight READ lineHeight NOTIFY geometryChanged)
    Q_PROPERTY(bool vertical READ vertical NOTIFY geometryChanged)

public:
    explicit DockSashItem(QObject* aParent);

    int x() const { return mBand.x(); }
    int y() const { return mBand.y(); }
    int width() const { return mBand.width(); }
    int height() const { return mBand.height(); }
    int lineX() const { return mLine.x(); }
    int lineY() const { return mLine.y(); }
    int lineWidth() const { return mLine.width(); }
    int lineHeight() const { return mLine.height(); }
    bool vertical() const { return mVertical; }

    QString splitId() const { return mSplitId; }
    int boundary() const { return mBoundary; }

    void setGeometry(const QRect& aBand, const QRect& aLine, bool aVertical);

    /// The seam's handle in the model. Called by QML on press/move/release.
    Q_INVOKABLE void beginDrag(int aPosition);
    Q_INVOKABLE void dragTo(int aPosition);
    Q_INVOKABLE void endDrag();

signals:
    void geometryChanged();

private:
    friend class DockLayout;
    DockLayout* mLayout = nullptr;
    QString mSplitId;
    int mBoundary = 0;
    QRect mBand;
    QRect mLine;
    bool mVertical = true;
};

/**
 * The docking model: a tree of splits and tab groups, its geometry, the drag
 * gesture and the persisted form.
 *
 * Architecture (see docs/design/ui/docking.md): the tree IS the layout. A leaf
 * is a group of tabs (the canvas is a leaf with no chrome and one fixed panel);
 * an inner node is a horizontal or vertical split with preferred pixel sizes.
 * The QML scene draws this model - tab strips, sashes and the drop preview -
 * and DockHost positions the native panel surfaces from the same rectangles,
 * so the QML chrome and the widget content cannot disagree.
 */
class DockLayout: public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList groups READ groups NOTIFY structureChanged)
    Q_PROPERTY(QVariantList sashes READ sashes NOTIFY structureChanged)
    Q_PROPERTY(int width READ width NOTIFY viewportChanged)
    Q_PROPERTY(int height READ height NOTIFY viewportChanged)
    Q_PROPERTY(int tabStripHeight READ tabStripHeight CONSTANT)
    Q_PROPERTY(bool dragActive READ dragActive NOTIFY dragChanged)
    Q_PROPERTY(QString dragPanelId READ dragPanelId NOTIFY dragChanged)
    Q_PROPERTY(QString dragTitle READ dragTitle NOTIFY dragChanged)
    Q_PROPERTY(int dragX READ dragX NOTIFY dragPositionChanged)
    Q_PROPERTY(int dragY READ dragY NOTIFY dragPositionChanged)
    // 0 none, 1 tab, 2 split, 3 outside (release floats the panel)
    Q_PROPERTY(int dropKind READ dropKind NOTIFY dropChanged)
    Q_PROPERTY(bool dropValid READ dropValid NOTIFY dropChanged)
    Q_PROPERTY(int dropArea READ dropArea NOTIFY dropChanged)
    Q_PROPERTY(QString dropGroupId READ dropGroupId NOTIFY dropChanged)
    Q_PROPERTY(int dropX READ dropX NOTIFY dropChanged)
    Q_PROPERTY(int dropY READ dropY NOTIFY dropChanged)
    Q_PROPERTY(int dropWidth READ dropWidth NOTIFY dropChanged)
    Q_PROPERTY(int dropHeight READ dropHeight NOTIFY dropChanged)

public:
    enum class DropKind { None = 0, Tab = 1, Split = 2, Outside = 3 };
    Q_ENUM(DropKind)

    explicit DockLayout(QObject* aParent = nullptr);
    ~DockLayout() override;

    // ---- registration -----------------------------------------------------
    /// Registers a panel and returns its stable item. Ids are unique; a second
    /// registration with the same id is refused (null).
    DockPanelItem* registerPanel(const DockPanelSpec& aSpec);
    DockPanelItem* panel(const QString& aId) const;
    QVector<DockPanelItem*> panels() const { return mPanels; }
    QStringList panelIds() const;

    // ---- the viewport -----------------------------------------------------
    QSize viewport() const { return mViewport; }
    int width() const { return mViewport.width(); }
    int height() const { return mViewport.height(); }
    int tabStripHeight() const { return dockMetrics::kTabStripHeight; }
    /// Recomputes every rectangle for this host size.
    void setViewport(const QSize& aSize);

    // ---- structure --------------------------------------------------------
    /// The default window: Tools | (Canvas / Animation) | Properties+Exports.
    /// Only meaningful after every panel has been registered.
    void buildDefaultLayout();
    /// Puts the layout back to its default, keeping registrations.
    void resetDefaultLayout();

    QVariantList groups() const;
    QVariantList sashes() const;
    int groupCount() const { return int(mGroupOrder.size()); }
    int sashCount() const { return int(mSashes.size()); }
    DockGroupItem* group(const QString& aId) const;
    QString groupIdForPanel(const QString& aPanelId) const;
    QStringList groupTabs(const QString& aGroupId) const;
    QString activePanel(const QString& aGroupId) const;
    QRect groupRect(const QString& aGroupId) const;
    QRect contentRect(const QString& aGroupId) const;
    DockArea panelArea(const QString& aPanelId) const;
    /// Every panel currently living in groups of an area (docked, any tab).
    QStringList panelsInArea(DockArea aArea) const;

    // ---- panel actions ----------------------------------------------------
    Q_INVOKABLE void activate(const QString& aPanelId);
    Q_INVOKABLE void activateNext(const QString& aGroupId, int aDelta);
    Q_INVOKABLE void focusPanel(const QString& aPanelId);
    Q_INVOKABLE void closePanel(const QString& aPanelId);
    Q_INVOKABLE void showPanel(const QString& aPanelId);
    Q_INVOKABLE void togglePanel(const QString& aPanelId);
    Q_INVOKABLE void floatPanel(const QString& aPanelId);
    Q_INVOKABLE void dockPanel(const QString& aPanelId);
    Q_INVOKABLE void movePanelToTab(const QString& aPanelId, const QString& aGroupId,
                                    int aIndex = -1);
    Q_INVOKABLE void splitPanel(const QString& aPanelId, const QString& aGroupId, int aArea);

    // ---- slots (the header's three toggles) -------------------------------
    Q_INVOKABLE void toggleArea(int aArea);
    bool areaChecked(DockArea aArea) const;
    bool areaAvailable(DockArea aArea) const;

    // ---- tab geometry reported by the QML view ---------------------------
    Q_INVOKABLE void setTabGeometry(const QString& aPanelId, int aX, int aWidth);

    // ---- tab drag ---------------------------------------------------------
    bool dragActive() const { return !mDragPanel.isEmpty(); }
    QString dragPanelId() const { return mDragPanel; }
    QString dragTitle() const;
    int dragX() const { return mDragPos.x(); }
    int dragY() const { return mDragPos.y(); }
    int dropKind() const { return int(mDrop.kind); }
    bool dropValid() const { return mDrop.kind != DropKind::None; }
    int dropArea() const { return int(mDrop.area); }
    QString dropGroupId() const { return mDrop.groupId; }
    int dropX() const { return mDrop.rect.x(); }
    int dropY() const { return mDrop.rect.y(); }
    int dropWidth() const { return mDrop.rect.width(); }
    int dropHeight() const { return mDrop.rect.height(); }

    Q_INVOKABLE void beginDrag(const QString& aPanelId, int aX, int aY);
    Q_INVOKABLE void updateDrag(int aX, int aY);
    Q_INVOKABLE void cancelDrag();
    /// Applies the current target (or floats the panel when the pointer left the
    /// host). Returns true when a panel move was performed.
    Q_INVOKABLE bool endDrag(int aX, int aY);

    // ---- sash drag --------------------------------------------------------
    void beginSashDrag(const QString& aSplitId, int aBoundary, int aPosition);
    void dragSashTo(int aPosition);
    void endSashDrag();

    // ---- persistence ------------------------------------------------------
    QJsonObject saveState() const;
    /// Restores a saved tree. Returns false (and leaves the layout untouched)
    /// for a state this version does not understand. Panels absent from the
    /// state are closed and keep their home area; unknown ids are ignored.
    bool restoreState(const QJsonObject& aState, QString* aError = nullptr);
    /// Version 0 was an area list ({left:[ids], right:[ids], bottom:[ids]}).
    /// Kept as a bridge for a saved layout from before the QML dock.
    bool restoreLegacyState(const QJsonObject& aState, QString* aError = nullptr);
    /// The floating window's screen geometry, as the host last placed it. The
    /// model only stores it; the host maps its own docked rect on first float.
    void setFloatGeometry(const QString& aPanelId, const QRect& aRect);

signals:
    void structureChanged();
    void layoutChanged();
    void viewportChanged();
    void dragChanged();
    void dragPositionChanged();
    void dropChanged();
    void panelStateChanged(const QString& aId);
    void floatingChanged(const QString& aId, bool aFloating);
    void focusRequested(const QString& aId);
    void floatingGeometryChanged(const QString& aId, const QRect& aRect);
    void areaStatesChanged();

private:
    struct Node;
    friend class DockSashItem;

    // tree
    Node* makeGroup(const QString& aPanelId);
    Node* makeSplit(Qt::Orientation aOrientation);
    Node* groupNode(const QString& aGroupId) const;
    Node* nodeOfPanel(const QString& aPanelId) const;
    Node* splitNode(const QString& aSplitId) const;
    Node* parentOf(const Node* aNode) const;
    bool containsCanvas(const Node* aNode) const;
    void measure(Node* aNode);
    void layoutNode(Node* aNode, const QRect& aRect);
    void assignAreas();
    void collapseSubtree(Node* aNode, bool aCollapsed);
    void pruneEmptyGroups();
    void removeNodeFromParent(Node* aNode);
    void detachPanelFromTree(const QString& aPanelId);
    void syncPanelStates();
    void rebuildViewObjects();
    void refreshNodeIndex();
    void syncGroupItems();
    void syncSashItems();
    void updateSashGeometry(Node* aSplit, int aBoundary, DockSashItem* aSash);

    DockArea areaOfGroupNode(const Node* aNode) const;
    Node* groupAt(int aX, int aY) const;
    int tabIndexAt(const Node* aGroup, int aX) const;
    void resolveDrop(int aX, int aY);
    void relayout();
    /// measure() + layoutNode() + assignAreas() only, no view sync or signals:
    /// an operation that changed the tree and then has to make a geometry
    /// decision (splitPanel) needs current rectangles, not the last relayout's.
    void updateComputedGeometry();
    void notifyStructure();
    void setPanelDocked(DockPanelItem* aPanel, Node* aGroup, bool aActive);
    void clearPanelPlacement(DockPanelItem* aPanel, bool aFloating);
    void ensurePanelInLayout(DockPanelItem* aPanel, DockArea aFallback);
    void insertPanelIntoTabGroup(Node* aGroup, const QString& aPanelId, int aIndex);
    void splitPanelAt(Node* aTarget, const QString& aPanelId, DockArea aSide,
                      int aPreferredExtent = 0);
    int halfRectIndex(DockArea aSide) const;

    QJsonValue nodeToJson(const Node* aNode) const;
    std::unique_ptr<Node> nodeFromJson(const QJsonValue& aValue, QStringList* aSeen,
                                       QString* aError);
    void sanitizeTree();

    struct DropTarget {
        DropKind kind = DropKind::None;
        DockArea area = DockArea::None;
        QString groupId;
        int index = -1;
        QRect rect;
        bool operator==(const DropTarget& aOther) const {
            return kind == aOther.kind && area == aOther.area && groupId == aOther.groupId
                   && index == aOther.index && rect == aOther.rect;
        }
    };

    QSize mViewport;
    std::unique_ptr<Node> mRoot;
    QVector<DockPanelItem*> mPanels;
    QHash<QString, DockPanelItem*> mPanelById;
    QVector<Node*> mGroupOrder;
    QHash<QString, Node*> mGroupById;
    QHash<QString, Node*> mSplitById;
    QVector<DockGroupItem*> mGroupItems;
    QVector<DockSashItem*> mSashes;
    QHash<QString, QString> mLastGroupId;
    QHash<QString, int> mLastTabIndex;
    QHash<QString, DockArea> mLastArea;

    // tab drag
    QString mDragPanel;
    QPoint mDragPos;
    DropTarget mDrop;
    bool mDragging = false;

    // sash drag
    QString mSashSplit;
    int mSashBoundary = 0;
    int mSashStartPos = 0;
    QVector<int> mSashStartSizes;
    bool mSashDragging = false;

    int mNextGroupId = 1;
    int mNextSplitId = 1;
};

} // namespace gui

#endif // GUI_DOCKLAYOUT_H
