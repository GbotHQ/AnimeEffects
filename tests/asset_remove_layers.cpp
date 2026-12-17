// Regression test for removing an asset that layers still use.
// harness: Qt Test (QApplication + QOpenGLWidget; no window is presented).
//
// Removing an asset from the assets panel used to be a dead end when any layer
// rendered from it: ResourceUpdater::remove found the live reference, put up
// "Some layers are still referenced by objects" and changed NOTHING, so the user
// had to find every layer by hand before the asset could go. The behaviour now
// is to offer to delete those layers with the asset, in ONE undo step.
//
// The pieces this pins, each of which can go wrong on its own:
//
//   1. WHICH layers reference an asset. An object renders from the layer node
//      its ImageKey serializes the address of, and that node is a layer UNDER
//      the asset's top node -- so the search must walk the asset's whole subtree,
//      and must not match a layer that renders from a DIFFERENT asset
//      (core::ObjectTree::findNodesUsingResource).
//
//   2. That the asset can actually be taken out: deleting the referencing
//      layers first drops every origin-keeping reference, so the asset tree is
//      no longer held (img::ResourceNode::isKeeped) when it is removed.
//
//   3. That ONE undo restores BOTH the asset and its layers, with the layers
//      back in their original sibling order. A multi-node removal replays its
//      commands in reverse, and both cmnd::RemoveTree and obj::RemoveItem
//      restore a node at a STORED index, so the removals have to be appended
//      highest sibling index first -- get that wrong and undo silently reorders
//      the layers (z-order changes).
//
//   4. That an asset nothing references is still removed on its own, with no
//      references and no layer touched.
//
//   5. That the Assets dock panel's "Delete unused" takes every unreferenced
//      asset and only those, leaving the referenced ones and every layer where
//      they were, that the panel offers it on its own header (no menu bar), and
//      that the panel's "Add Assets" goes through the injected file chooser. The
//      modal picker the layer panels open has neither verb - it only selects.
//
// Headless but for a GL context: constructing a core::LayerNode's default
// ImageKey (LayerNode::setDefaultImage) binds GL through its GridMesh, so, like
// psd_layer_identity, this runs under xvfb with a current context. Run:
//   xvfb-run -a ./build/tests/Debug/asset_remove_layers
#include <QApplication>
#include <QAction>
#include <QFile>
#include <QFileSystemWatcher>
#include <QJsonObject>
#include <QMenuBar>
#include <QOpenGLVersionFunctions>
#include <QOpenGLWidget>
#include <QStringList>
#include <QSurfaceFormat>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>
#include <QTreeWidgetItem>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "XC.h"
#include "XCAssert.h"
#include "XCReport.h"
#include "cmnd/Stack.h"
#include "core/FolderNode.h"
#include "core/ImageKey.h"
#include "core/LayerNode.h"
#include "core/ObjectTree.h"
#include "core/Project.h"
#include "gl/Global.h"
#include "gui/AudioPlaybackWidget.h"
#include "gui/GUIResources.h"
#include "gui/KeyCommandDelivery.h"
#include "gui/AssetsWidget.h"
#include "gui/MainWindow.h"
#include "gui/ResourceDialog.h"
#include "gui/ResourceTreeWidget.h"
#include "gui/ViaPoint.h"
#include "gui/res/res_Item.h"
#include "gui/res/res_ResourceUpdater.h"
#include "img/PsdImport.h"
#include "img/ResourceNode.h"
#include "img/Util.h"

// ---------------------------------------------------------------------------
// Harness: a failing XC_ASSERT or XC_FATAL_ERROR is a test failure, not a crash
// log. Same handlers as psd_relink_safety / psd_layer_identity.
// ---------------------------------------------------------------------------
namespace {

class TestAssertHandler: public XCAssertHandler {
public:
    void failure() const override {
        std::printf("FAIL: XC_ASSERT\n");
        std::exit(1);
    }
};

class TestErrorHandler: public XCErrorHandler {
public:
    void critical(const QString&, const QString& aInfo, const QString&) const override {
        std::printf("FAIL: XC_FATAL_ERROR %s\n", aInfo.toUtf8().data());
        std::exit(1);
    }
};

TestAssertHandler gAssertHandler;
TestErrorHandler gErrorHandler;
} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

// Every CHECK is a Qt Test assertion. qVerify is non-fatal and records the
// file:line, so the case keeps reporting what the old line-printed FAIL did and
// the JUnit entry names the case. The return keeps the early-out the old macro
// had (a failed precondition must not drive the rest of the fixture).
#define CHECK(cond)                                                                                          \
    do {                                                                                                     \
        if (!QTest::qVerify((cond), #cond, "", __FILE__, __LINE__))                                          \
            return 1;                                                                                        \
    } while (false)

// ---------------------------------------------------------------------------
// A minimal PSD writer: the test needs a real source file that psd-core
// parses into an asset tree with layers that carry images. Copied from
// psd_relink_safety (the same shape psd-core accepts).
// ---------------------------------------------------------------------------
namespace {

class ByteWriter {
public:
    void u8(uint8 aValue) { mData.push_back((char)aValue); }
    void u16(uint16 aValue) {
        u8((uint8)((aValue >> 8) & 0xff));
        u8((uint8)(aValue & 0xff));
    }
    void u32(uint32 aValue) {
        u16((uint16)((aValue >> 16) & 0xffff));
        u16((uint16)(aValue & 0xffff));
    }
    void raw(const std::string& aValue) { mData += aValue; }
    void append(const ByteWriter& aRhs) { mData += aRhs.mData; }
    void name(const QString& aValue) {
        const QByteArray bytes = aValue.toUtf8();
        u8((uint8)bytes.size());
        mData.append(bytes.constData(), bytes.size());
        while (mData.size() % 4 != 0) {
            u8(0);
        }
    }
    const std::string& data() const { return mData; }

private:
    std::string mData;
};

void writeInfo(ByteWriter& aDst, const char* aKey, const std::string& aPayload) {
    aDst.raw("8BIM");
    aDst.raw(aKey);
    aDst.u32((uint32)aPayload.size());
    aDst.raw(aPayload);
}

struct LayerSpec {
    QString name;
    QString identity;
    uint8 rgb[3];
};

std::string layerRecord(const LayerSpec& aSpec) {
    ByteWriter w;
    w.u32(0);
    w.u32(0);
    w.u32(2);
    w.u32(2);
    w.u16(3);
    for (int c = 0; c < 3; ++c) {
        w.u16((uint16)c);
        w.u32(6);
    }
    w.raw("8BIM");
    w.raw("norm");
    w.u8(255);
    w.u8(0);
    w.u8(0);
    w.u8(0);

    ByteWriter extra;
    extra.u32(0);
    extra.u32(0);
    extra.name(aSpec.name);
    if (!aSpec.identity.isEmpty()) {
        ByteWriter id;
        id.u32((uint32)aSpec.identity.toUInt());
        writeInfo(extra, "lyid", id.data());
    }
    w.u32((uint32)extra.data().size());
    return w.data() + extra.data();
}

std::string layerChannelData(const LayerSpec& aSpec) {
    ByteWriter w;
    for (int c = 0; c < 3; ++c) {
        w.u16(0);
        for (int i = 0; i < 4; ++i) {
            w.u8(aSpec.rgb[c]);
        }
    }
    return w.data();
}

std::string buildPsd(const std::vector<LayerSpec>& aLayers) {
    ByteWriter records;
    ByteWriter channelData;
    for (const LayerSpec& spec : aLayers) {
        records.raw(layerRecord(spec));
        channelData.raw(layerChannelData(spec));
    }

    ByteWriter layers;
    layers.u16((uint16)aLayers.size());
    layers.append(records);

    ByteWriter layerAndMask;
    layerAndMask.u32((uint32)(layers.data().size() + channelData.data().size()));
    layerAndMask.append(layers);
    layerAndMask.append(channelData);
    layerAndMask.u32(0);

    ByteWriter file;
    file.raw("8BPS");
    file.u16(1);
    for (int i = 0; i < 6; ++i) {
        file.u8(0);
    }
    file.u16(3);
    file.u32(2); // height
    file.u32(2); // width
    file.u16(8);
    file.u16(3);
    file.u32(0);
    file.u32(0);
    file.u32((uint32)layerAndMask.data().size());
    file.append(layerAndMask);

    file.u16(0);
    for (int i = 0; i < 3; ++i) {
        for (int p = 0; p < 4; ++p) {
            file.u8(0x40);
        }
    }
    return file.data();
}

bool writeBytes(const QString& aPath, const std::string& aData) {
    QFile file(aPath);
    if (!file.open(QFile::WriteOnly)) {
        return false;
    }
    return file.write(aData.c_str(), (qint64)aData.size()) == (qint64)aData.size();
}

img::ResourceNode* createTreeFromPsd(const std::string& aPsd) {
    QString error;
    const std::shared_ptr<img::PsdDocument> document =
        img::readPsd(QByteArray::fromStdString(aPsd), &error);
    if (!document) {
        std::printf("FAIL %d: psd parse: %s\n", __LINE__, qPrintable(error));
        return nullptr;
    }
    return img::Util::createResourceNodes(*document, true);
}

img::ResourceNode* findNode(img::ResourceNode* aRoot, const QString& aIdentifier) {
    if (aRoot->data().identifier() == aIdentifier) {
        return aRoot;
    }
    for (auto child : aRoot->children()) {
        if (img::ResourceNode* found = findNode(child, aIdentifier)) {
            return found;
        }
    }
    return nullptr;
}

class TestAnimator: public core::Animator {
public:
    virtual core::Frame currentFrame() const override { return core::Frame(); }
    virtual void stop() override {}
    virtual void suspend() override {}
    virtual void resume() override {}
    virtual bool isSuspended() const override { return false; }
};

// ---------------------------------------------------------------------------
// One project: a resource root directory, the shared GUI resources, the
// ViaPoint the asset removal reaches the object tree through, and both trees.
// ---------------------------------------------------------------------------
class Fixture {
public:
    Fixture():
        mDir(),
        mAnimator(),
        mResources(QStringLiteral(":")),
        mVia(nullptr),
        mProject(QString(), mAnimator, nullptr),
        mResTree(mVia, false, nullptr) {
        mProject.setFileName(mDir.filePath(QStringLiteral("project.anie")));
        // The asset removal deletes the layers that reference a removed asset through the
        // DOCUMENT (ctrl::tree::appendDeleteNodes), which is what the QML tree derives its
        // rows from: there is no view to keep in step and nothing to hand over.
        mVia.setProject(&mProject);
    }

    core::Project& project() { return mProject; }
    gui::ViaPoint& via() { return mVia; }
    gui::ResourceTreeWidget& resourceTree() { return mResTree; }
    cmnd::Stack& stack() { return mProject.commandStack(); }

    // A PSD on disk, imported as one asset of this project.
    img::ResourceNode* registerAsset(const QString& aRelPath, const std::string& aPsd) {
        if (!writeBytes(mDir.filePath(aRelPath), aPsd)) {
            return nullptr;
        }
        std::unique_ptr<img::ResourceNode> root(createTreeFromPsd(aPsd));
        if (!root) {
            return nullptr;
        }
        mProject.resourceHolder().pushImageTree(*root, mDir.filePath(aRelPath));
        return root.release();
    }

    // A PSD written to this fixture's directory but NOT registered yet: what the
    // panel's add path imports when the file chooser answers with it.
    QString writeAssetFile(const QString& aRelPath, const std::string& aPsd) {
        const QString path = mDir.filePath(aRelPath);
        return writeBytes(path, aPsd) ? path : QString();
    }

    // The top-level folder every project object tree has.
    core::FolderNode* grabTopFolder() {
        auto* top = new core::FolderNode(QStringLiteral("root"));
        mProject.objectTree().grabTopNode(top);
        return top;
    }

    // A layer node under aParent. With aResource null it renders from nothing and
    // so references no asset.
    core::LayerNode* addLayer(core::FolderNode& aParent, const QString& aName, img::ResourceNode* aResource) {
        auto* node = new core::LayerNode(aName, mProject.objectTree().shaderHolder());
        aParent.children().pushBack(node);
        if (aResource) {
            node->setDefaultImage(aResource->handle());
        }
        return node;
    }

    // Builds the resource tree from the project, the way opening it does.
    void showProject() { mResTree.setProject(&mProject); }

    int assetCount() const { return (int)mProject.resourceHolder().imageTrees().size(); }

    bool holdsAsset(const img::ResourceNode* aTop) const {
        for (auto& tree : mProject.resourceHolder().imageTrees()) {
            if (tree.topNode == aTop) {
                return true;
            }
        }
        return false;
    }

    gui::res::Item* assetItem(const img::ResourceNode* aTop) {
        for (int i = 0; i < mResTree.topLevelItemCount(); ++i) {
            if (gui::res::Item* item = gui::res::Item::cast(mResTree.topLevelItem(i))) {
                if (&item->node() == aTop) {
                    return item;
                }
            }
        }
        return nullptr;
    }

    // The names of the top folder's children, in model order.
    QStringList childNames(core::FolderNode& aParent) {
        QStringList names;
        for (auto child : aParent.children()) {
            names << child->name();
        }
        return names;
    }

private:
    QTemporaryDir mDir;
    TestAnimator mAnimator;
    gui::GUIResources mResources;
    gui::ViaPoint mVia;
    core::Project mProject;
    gui::ResourceTreeWidget mResTree;
};
} // namespace

// ---------------------------------------------------------------------------
// Link stubs for the gui classes these sources reference but that this test does
// not drive, following the convention in psd_relink_safety.
// ---------------------------------------------------------------------------

namespace gui {
// This target builds no window and sends no key, so the application's key path
// (which gui/MainWindow.h names) is a stub.
bool KeyCommandDelivery::press(const QKeyEvent&) { return false; }
bool KeyCommandDelivery::release(const QKeyEvent&) { return false; }
// The QML accessibility factory is irrelevant here (no QML scene is built), so
// it is stubbed rather than pulling the Qt Quick stack into this target.
void installQmlFormAccessibility() {}
} // namespace gui

namespace {
QFileSystemWatcher* gTestWatcher = nullptr;
}
void gui::MainWindow::autoSave() {}
void gui::MainWindow::onGeneralSettingsApplied() {}
QFileSystemWatcher* gui::MainWindow::getWatcher() {
    if (!gTestWatcher) {
        gTestWatcher = new QFileSystemWatcher();
    }
    return gTestWatcher;
}
void gui::MainWindow::showInfoPopup(const QString&, const QString&, const QString&, const QString&) {}

// ---------------------------------------------------------------------------
// 1. The search walks the asset's whole subtree and matches only THIS asset.
//
// A layer renders from one of the asset's LAYER nodes, not from its top node, so
// a search that compared the top node alone would find nothing and the asset
// could never be removed with its layers. And a layer that renders from a
// DIFFERENT asset must not be collected -- deleting it would destroy unrelated
// work.
// ---------------------------------------------------------------------------
static int testReferencesAreFoundThroughTheAsset() {
    Fixture fixture;

    img::ResourceNode* assetA =
        fixture.registerAsset(QStringLiteral("a.psd"), buildPsd({{QStringLiteral("A1"), QStringLiteral("1"), {(uint8)200, 30, 30}}, {QStringLiteral("A2"), QStringLiteral("2"), {(uint8)30, 200, 30}}}));
    img::ResourceNode* assetB =
        fixture.registerAsset(QStringLiteral("b.psd"), buildPsd({{QStringLiteral("B1"), QStringLiteral("3"), {(uint8)30, 30, 200}}}));
    CHECK(assetA);
    CHECK(assetB);

    core::FolderNode* top = fixture.grabTopFolder();
    img::ResourceNode* a1 = findNode(assetA, QStringLiteral("A1"));
    img::ResourceNode* a2 = findNode(assetA, QStringLiteral("A2"));
    img::ResourceNode* b1 = findNode(assetB, QStringLiteral("B1"));
    CHECK(a1);
    CHECK(a2);
    CHECK(b1);

    core::LayerNode* usesA1 = fixture.addLayer(*top, QStringLiteral("usesA1"), a1);
    core::LayerNode* usesA2 = fixture.addLayer(*top, QStringLiteral("usesA2"), a2);
    core::LayerNode* usesB1 = fixture.addLayer(*top, QStringLiteral("usesB1"), b1);
    core::LayerNode* usesNothing = fixture.addLayer(*top, QStringLiteral("usesNothing"), nullptr);
    CHECK(usesA1);
    CHECK(usesA2);
    CHECK(usesB1);
    CHECK(usesNothing);

    QVector<core::ObjectNode*> refsA = fixture.project().objectTree().findNodesUsingResource(*assetA);
    CHECK(refsA.size() == 2);
    CHECK(refsA.contains(usesA1));
    CHECK(refsA.contains(usesA2));

    QVector<core::ObjectNode*> refsB = fixture.project().objectTree().findNodesUsingResource(*assetB);
    CHECK(refsB.size() == 1);
    CHECK(refsB.contains(usesB1));
    CHECK(!refsB.contains(usesNothing));
    return 0;
}

// ---------------------------------------------------------------------------
// 2. Removing a referenced asset takes its layers, in ONE undo step, and undo
//    restores every layer to its original position.
//
// The referencing layers sit at sibling indices 1 and 3 (with unrelated layers
// around them) on purpose: the removals have to be appended highest index first
// for undo to put them back in order. If that is wrong, the count still matches
// and only the ORDER moves -- a z-order change with no other symptom.
// ---------------------------------------------------------------------------
static int testRemoveTakesItsLayersInOneUndoStep() {
    Fixture fixture;

    img::ResourceNode* asset =
        fixture.registerAsset(QStringLiteral("a.psd"), buildPsd({{QStringLiteral("A1"), QStringLiteral("1"), {(uint8)200, 30, 30}}, {QStringLiteral("A2"), QStringLiteral("2"), {(uint8)30, 200, 30}}}));
    img::ResourceNode* other = fixture.registerAsset(QStringLiteral("b.psd"), buildPsd({{QStringLiteral("B1"), QStringLiteral("3"), {(uint8)30, 30, 200}}}));
    CHECK(asset);
    CHECK(other);

    core::FolderNode* top = fixture.grabTopFolder();
    img::ResourceNode* a1 = findNode(asset, QStringLiteral("A1"));
    img::ResourceNode* a2 = findNode(asset, QStringLiteral("A2"));
    img::ResourceNode* b1 = findNode(other, QStringLiteral("B1"));
    CHECK(a1);
    CHECK(a2);
    CHECK(b1);

    // [X, usesA1, Y, usesA2, Z] -- the two referencing layers are the 1st and 3rd
    fixture.addLayer(*top, QStringLiteral("X"), nullptr);
    core::LayerNode* usesA1 = fixture.addLayer(*top, QStringLiteral("usesA1"), a1);
    fixture.addLayer(*top, QStringLiteral("Y"), nullptr);
    core::LayerNode* usesA2 = fixture.addLayer(*top, QStringLiteral("usesA2"), a2);
    fixture.addLayer(*top, QStringLiteral("Z"), b1);

    CHECK(top->children().size() == 5);
    CHECK(a1->isKeeped()); // the layers render from it
    CHECK(a2->isKeeped());

    fixture.showProject();
    gui::res::Item* item = fixture.assetItem(asset);
    CHECK(item);

    QVector<core::ObjectNode*> refs = fixture.project().objectTree().findNodesUsingResource(*asset);
    CHECK(refs.size() == 2);
    CHECK(refs.contains(usesA1));
    CHECK(refs.contains(usesA2));

    gui::res::ResourceUpdater updater(fixture.via(), fixture.project());
    CHECK(updater.remove(fixture.resourceTree(), *item, refs));

    // the asset is gone, and the layers that rendered from it are gone with it
    CHECK(!fixture.holdsAsset(asset));
    CHECK(fixture.holdsAsset(other)); // the unrelated asset is untouched
    CHECK(fixture.assetCount() == 1);
    CHECK(fixture.resourceTree().topLevelItemCount() == 1);
    CHECK(!a1->isKeeped());
    CHECK(!a2->isKeeped());
    CHECK(top->children().size() == 3);
    CHECK(fixture.childNames(*top) == QStringList({QStringLiteral("X"), QStringLiteral("Y"), QStringLiteral("Z")}));
    CHECK(fixture.stack().isEdited());

    // ONE undo brings back BOTH the asset and its layers, and Order survives.
    fixture.stack().undo();
    CHECK(fixture.assetCount() == 2);
    CHECK(fixture.holdsAsset(asset));
    CHECK(fixture.resourceTree().topLevelItemCount() == 2);
    CHECK(top->children().size() == 5);
    CHECK(fixture.childNames(*top) == QStringList({QStringLiteral("X"), QStringLiteral("usesA1"), QStringLiteral("Y"), QStringLiteral("usesA2"), QStringLiteral("Z")}));
    CHECK(a1->isKeeped());
    CHECK(a2->isKeeped());
    CHECK(fixture.project().objectTree().findNodesUsingResource(*asset).size() == 2);

    // and redo removes them again, in order
    fixture.stack().redo();
    CHECK(top->children().size() == 3);
    CHECK(fixture.childNames(*top) == QStringList({QStringLiteral("X"), QStringLiteral("Y"), QStringLiteral("Z")}));
    CHECK(!fixture.holdsAsset(asset));
    CHECK(fixture.resourceTree().topLevelItemCount() == 1);
    return 0;
}

// ---------------------------------------------------------------------------
// 3. An asset nothing references is removed on its own: no references are
//    offered, no layer is touched, and the removal still undoes.
// ---------------------------------------------------------------------------
static int testUnreferencedAssetIsRemovedAlone() {
    Fixture fixture;

    img::ResourceNode* asset = fixture.registerAsset(QStringLiteral("a.psd"), buildPsd({{QStringLiteral("A1"), QStringLiteral("1"), {(uint8)200, 30, 30}}}));
    CHECK(asset);

    core::FolderNode* top = fixture.grabTopFolder();
    fixture.addLayer(*top, QStringLiteral("kept"), nullptr);

    fixture.showProject();
    gui::res::Item* item = fixture.assetItem(asset);
    CHECK(item);

    QVector<core::ObjectNode*> refs = fixture.project().objectTree().findNodesUsingResource(*asset);
    CHECK(refs.isEmpty());

    gui::res::ResourceUpdater updater(fixture.via(), fixture.project());
    CHECK(updater.remove(fixture.resourceTree(), *item, refs));

    CHECK(fixture.project().resourceHolder().imageTrees().empty());
    CHECK(fixture.resourceTree().topLevelItemCount() == 0);
    CHECK(top->children().size() == 1); // the unrelated layer was never touched
    CHECK(fixture.childNames(*top) == QStringList({QStringLiteral("kept")}));

    fixture.stack().undo();
    CHECK(fixture.project().resourceHolder().imageTrees().size() == 1);
    CHECK(fixture.resourceTree().topLevelItemCount() == 1);
    CHECK(top->children().size() == 1);
    return 0;
}

// ---------------------------------------------------------------------------
// 4. "Delete unused" removes every asset no layer renders from, and leaves the
//    referenced ones -- and every layer -- exactly where they were. What it
//    removed is still undoable, and the count it reports is what went.
// ---------------------------------------------------------------------------
static int testDeleteUnusedRemovesOnlyUnreferenced() {
    Fixture fixture;

    img::ResourceNode* used = fixture.registerAsset(QStringLiteral("used.psd"), buildPsd({{QStringLiteral("U1"), QStringLiteral("1"), {(uint8)10, 20, 30}}}));
    img::ResourceNode* alsoUsed =
        fixture.registerAsset(QStringLiteral("alsoused.psd"), buildPsd({{QStringLiteral("V1"), QStringLiteral("2"), {(uint8)40, 50, 60}}}));
    img::ResourceNode* unused = fixture.registerAsset(QStringLiteral("unused.psd"), buildPsd({{QStringLiteral("W1"), QStringLiteral("3"), {(uint8)70, 80, 90}}}));
    CHECK(used);
    CHECK(alsoUsed);
    CHECK(unused);

    core::FolderNode* top = fixture.grabTopFolder();
    img::ResourceNode* u1 = findNode(used, QStringLiteral("U1"));
    img::ResourceNode* v1 = findNode(alsoUsed, QStringLiteral("V1"));
    CHECK(u1);
    CHECK(v1);
    fixture.addLayer(*top, QStringLiteral("usesUsed"), u1);
    fixture.addLayer(*top, QStringLiteral("usesAlsoUsed"), v1);
    fixture.addLayer(*top, QStringLiteral("usesNothing"), nullptr);

    fixture.showProject();
    CHECK(fixture.assetCount() == 3);
    CHECK(fixture.resourceTree().topLevelItemCount() == 3);

    const int removed = fixture.resourceTree().removeUnusedAssets();
    CHECK(removed == 1);
    CHECK(fixture.assetCount() == 2);
    CHECK(fixture.resourceTree().topLevelItemCount() == 2);
    CHECK(fixture.holdsAsset(used));
    CHECK(fixture.holdsAsset(alsoUsed));
    CHECK(!fixture.holdsAsset(unused));
    // Nothing but the unused asset moved: every layer stayed put.
    CHECK(top->children().size() == 3);
    CHECK(fixture.childNames(*top) == QStringList({QStringLiteral("usesUsed"), QStringLiteral("usesAlsoUsed"), QStringLiteral("usesNothing")}));
    CHECK(fixture.stack().isEdited());

    fixture.stack().undo();
    CHECK(fixture.assetCount() == 3);
    CHECK(fixture.holdsAsset(unused));
    CHECK(fixture.resourceTree().topLevelItemCount() == 3);
    return 0;
}

// ---------------------------------------------------------------------------
// 5. With nothing unused the bulk action is a no-op: no asset goes, and it
//    reports zero -- which is what stops the dialog claiming a deletion.
// ---------------------------------------------------------------------------
static int testDeleteUnusedWithNothingToDelete() {
    Fixture fixture;

    img::ResourceNode* asset = fixture.registerAsset(QStringLiteral("a.psd"), buildPsd({{QStringLiteral("A1"), QStringLiteral("1"), {(uint8)1, 2, 3}}}));
    CHECK(asset);
    core::FolderNode* top = fixture.grabTopFolder();
    fixture.addLayer(*top, QStringLiteral("usesIt"), findNode(asset, QStringLiteral("A1")));
    fixture.showProject();

    CHECK(fixture.resourceTree().removeUnusedAssets() == 0);
    CHECK(fixture.assetCount() == 1);
    CHECK(fixture.resourceTree().topLevelItemCount() == 1);
    CHECK(!fixture.stack().isEdited());
    return 0;
}

// ---------------------------------------------------------------------------
// 6. The Assets dock panel carries "Delete unused" on its own header, and
//    pressing the control removes the unused asset. This is the wiring the unit
//    test above cannot see: 5 proves the tree removes the right assets, this
//    proves the panel offers the command at all - from a QToolButton, not a menu
//    bar (a dock panel has none).
// ---------------------------------------------------------------------------
static int testPanelExposesDeleteUnused() {
    Fixture fixture;

    img::ResourceNode* used = fixture.registerAsset(QStringLiteral("used.psd"), buildPsd({{QStringLiteral("U1"), QStringLiteral("1"), {(uint8)10, 20, 30}}}));
    img::ResourceNode* unused = fixture.registerAsset(QStringLiteral("unused.psd"), buildPsd({{QStringLiteral("W1"), QStringLiteral("3"), {(uint8)70, 80, 90}}}));
    CHECK(used);
    CHECK(unused);

    core::FolderNode* top = fixture.grabTopFolder();
    fixture.addLayer(*top, QStringLiteral("usesUsed"), findNode(used, QStringLiteral("U1")));

    gui::AssetsWidget panel(fixture.via(), nullptr);

    // No project: both whole-set verbs are refused rather than no-ops behind a
    // clickable control.
    CHECK(panel.deleteUnusedAction());
    CHECK(panel.addAssetsAction());
    CHECK(!panel.deleteUnusedAction()->isEnabled());
    CHECK(!panel.addAssetsAction()->isEnabled());

    panel.setProject(&fixture.project());
    CHECK(panel.deleteUnusedAction()->isEnabled());
    CHECK(panel.addAssetsAction()->isEnabled());

    // The panel itself has no menu bar anywhere: the verbs live on the header's
    // buttons, which is what a user can actually press.
    CHECK(panel.findChild<QMenuBar*>() == nullptr);
    QAction* action = panel.deleteUnusedAction();
    CHECK(action->text() == QStringLiteral("Delete unused"));
    auto* button = panel.findChild<QToolButton*>(QStringLiteral("assetsDeleteUnusedButton"));
    CHECK(button);
    CHECK(button->defaultAction() == action);

    button->click();

    CHECK(fixture.assetCount() == 1);
    CHECK(fixture.holdsAsset(used));
    CHECK(!fixture.holdsAsset(unused));
    CHECK(top->children().size() == 1); // the only layer was never touched
    return 0;
}

// ---------------------------------------------------------------------------
// 7. The panel's "Add Assets" ends in the file chooser; the chooser is injected
//    so this gate can answer with a fixture path and never opens a real dialog.
//    The import itself is the tree's own load path.
// ---------------------------------------------------------------------------
static int testPanelAddAssetsUsesFileChooser() {
    Fixture fixture;
    const QString path = fixture.writeAssetFile(
        QStringLiteral("added.psd"),
        buildPsd({{QStringLiteral("L1"), QStringLiteral("1"), {(uint8)4, 5, 6}}})
    );
    CHECK(!path.isEmpty());

    gui::AssetsWidget panel(fixture.via(), nullptr);
    panel.setProject(&fixture.project());
    CHECK(panel.tree()->topLevelItemCount() == 0);
    CHECK(fixture.assetCount() == 0);

    bool chooserCalled = false;
    panel.setFileChooser([&](QWidget*) {
        chooserCalled = true;
        return QStringList{path};
    });

    QAction* action = panel.addAssetsAction();
    CHECK(action);
    CHECK(action->text() == QStringLiteral("Add Assets"));
    auto* button = panel.findChild<QToolButton*>(QStringLiteral("assetsAddButton"));
    CHECK(button);
    CHECK(button->defaultAction() == action);

    button->click();

    CHECK(chooserCalled);
    CHECK(fixture.assetCount() == 1);
    CHECK(panel.tree()->topLevelItemCount() == 1);
    return 0;
}

// ---------------------------------------------------------------------------
// 8. The modal picker the layer panels open -- the only ResourceDialog left --
//    has no menu bar and no whole-set verbs. This is the design boundary,
//    asserted so a later edit that adds them unconditionally fails here.
// ---------------------------------------------------------------------------
static int testModalPickerHasNoWholeSetVerbs() {
    Fixture fixture;
    fixture.registerAsset(QStringLiteral("a.psd"), buildPsd({{QStringLiteral("A1"), QStringLiteral("1"), {(uint8)1, 2, 3}}}));

    gui::ResourceDialog dialog(fixture.via(), nullptr);
    dialog.setProject(&fixture.project());

    CHECK(dialog.findChild<QMenuBar*>() == nullptr);
    CHECK(dialog.findChild<QToolButton*>(QStringLiteral("assetsDeleteUnusedButton")) == nullptr);
    CHECK(dialog.findChild<QToolButton*>(QStringLiteral("assetsAddButton")) == nullptr);
    return 0;
}

// ---------------------------------------------------------------------------
#define RUN_TEST(fn)                                                                                          \
    do {                                                                                                      \
        const int aeTestResult = fn();                                                                        \
        if (aeTestResult != 0 && !QTest::currentTestFailed())                                                 \
            QFAIL(#fn " returned a failure");                                                                  \
    } while (false)

class TestAssetRemoveLayers: public QObject {
    Q_OBJECT

    QOpenGLWidget* mGlWidget = nullptr;

private slots:
    void initTestCase() {
        // A live GL context: core::LayerNode's default ImageKey binds GL through its
        // GridMesh, so the layers this test builds need one (cf. psd_layer_identity).
        QSurfaceFormat fmt = QSurfaceFormat::defaultFormat();
        fmt.setProfile(QSurfaceFormat::CoreProfile);
        fmt.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
        QSurfaceFormat::setDefaultFormat(fmt);
        mGlWidget = new QOpenGLWidget;
        mGlWidget->resize(4, 4);
        mGlWidget->show();
        mGlWidget->makeCurrent();
        QVERIFY2(mGlWidget->context(), "GL context");
        auto* funcs = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(mGlWidget->context());
        QVERIFY2(funcs && funcs->initializeOpenGLFunctions(), "GL funcs");
        gl::Global::setContext(*mGlWidget);
        gl::Global::setFunctions(*funcs);
    }

    void cleanupTestCase() {
        delete mGlWidget;
        mGlWidget = nullptr;
    }

    // Each case was one entry in the old hand-written table (and its <n> argument).
    // The body is unchanged; RUN_TEST keeps a non-CHECK early return a failure.
    void referencesFound() { RUN_TEST(testReferencesAreFoundThroughTheAsset); }
    void removeTakesItsLayersInOneUndoStep() { RUN_TEST(testRemoveTakesItsLayersInOneUndoStep); }
    void unreferencedAssetRemovedAlone() { RUN_TEST(testUnreferencedAssetIsRemovedAlone); }
    void deleteUnusedRemovesOnlyUnreferenced() { RUN_TEST(testDeleteUnusedRemovesOnlyUnreferenced); }
    void deleteUnusedWithNothingToDelete() { RUN_TEST(testDeleteUnusedWithNothingToDelete); }
    void panelExposesDeleteUnused() { RUN_TEST(testPanelExposesDeleteUnused); }
    void panelAddAssetsUsesFileChooser() { RUN_TEST(testPanelAddAssetsUsesFileChooser); }
    void modalPickerHasNoWholeSetVerbs() { RUN_TEST(testModalPickerHasNoWholeSetVerbs); }
};

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    TestAssetRemoveLayers test;
    return QTest::qExec(&test, argc, argv);
}

#include "asset_remove_layers.moc"
