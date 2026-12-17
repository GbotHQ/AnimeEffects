// Opacity's WORLD value: what playback hands the renderer.
//
// The reported defect was "anything above 0 is full opacity and a folder's
// opacity does nothing". Both are the same fact one layer below the pixels: the
// renderer scales a layer's present alpha by TimeKeyExpans::worldOpacity(), and
// a folder's opacity only reaches its children through that product. This gate
// drives the production core::TimeKeyBlender over a real folder/layer tree and
// reads the same expansions TimeCacheAccessor hands the renderer:
//
//   [1] a layer at 50% has worldOpacity 0.5 - not the 1.0 the opaque frame used;
//   [2] 0% is 0 (the fix must not clamp everything to opaque);
//   [3] a folder at 50% halves a full-opacity child's world value;
//   [4] nested opacities MULTIPLY (0.5 * 0.5 = 0.25);
//   [5] a folder's animated opacity changes the child per frame;
//   [6] both storages answer the same: a channel-track base value and an
//       explicit channel key at the playhead.
//
// Headless: no GL, no widgets, no .anie fixture. The pixel half of the same
// contract is tests/opacity_pixels.cpp (display).
// harness: Qt Test (QTEST_GUILESS_MAIN; no window, no GL)
#include <QTest>
#include <cmath>

#include "XCAssert.h"
#include "core/ChannelTrack.h"
#include "core/Frame.h"
#include "core/ObjectNode.h"
#include "core/TimeInfo.h"
#include "core/TimeKeyBlender.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"

namespace core {
// Minimal ObjectNode owning a real TimeLine; the tree is what the blender walks.
class TestNode: public ObjectNode {
    TimeLine mTimeLine;
    ObjectType mType;

public:
    explicit TestNode(ObjectType aType): mType(aType) {}
    ObjectType type() const override { return mType; }
    void setName(const QString&) override {}
    const QString& name() const override {
        static QString s;
        return s;
    }
    float initialDepth() const override { return 0; }
    void setVisibility(bool) override {}
    bool isVisible() const override { return true; }
    void setSlimDown(bool) override {}
    bool isSlimmedDown() const override { return false; }
    bool canHoldChild() const override { return mType == ObjectType_Folder; }
    void setInitialRect(const QRect&) override {}
    QRect initialRect() const override { return QRect(); }
    bool serialize(Serializer&) const override { return true; }
    bool deserialize(Deserializer&) override { return true; }
    TimeLine* timeLine() override { return &mTimeLine; }
    const TimeLine* timeLine() const override { return &mTimeLine; }
};
} // namespace core

namespace {

class HarnessAssertHandler: public XCAssertHandler {
public:
    void failure() const override { std::abort(); }
};
class HarnessErrorHandler: public XCErrorHandler {
public:
    void critical(const QString&, const QString&, const QString&) const override { std::abort(); }
};
HarnessAssertHandler gAssertHandler;
HarnessErrorHandler gErrorHandler;

bool nearly(float a, float b) { return std::fabs(a - b) <= 1e-4f; }

// One blend at aFrame through the production blender, read the way the renderer
// reads it: the node's TimeKeyExpans from the tree's current cache. The walk
// starts at the TREE ROOT because a folder's opacity reaches its child through
// the blender's parent multiplication.
float worldAt(core::TestNode& aRoot, core::TestNode& aNode, int aFrame) {
    core::TimeInfo time;
    time.fps = 24;
    time.frameRange = util::Range(0, 30);
    time.frame = core::Frame(aFrame);

    core::TimeKeyBlender blender(aRoot, /*aUseWorking=*/false);
    blender.clearCaches(&aRoot);
    blender.updateCurrents(&aRoot, time);

    const core::TimeKeyExpans& expans = aNode.timeLine()->current();
    return expans.worldOpacity();
}

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestOpacityWorld: public QObject {
    Q_OBJECT

private slots:
    void worldOpacity() {
        core::TestNode root(core::ObjectType_Folder);
        auto* folder = new core::TestNode(core::ObjectType_Folder);
        auto* layer = new core::TestNode(core::ObjectType_Layer);
        root.children().pushBack(folder);
        folder->children().pushBack(layer);

        // [1] A 50% layer: the world value the renderer multiplies its present alpha
        // by must be 0.5. The regression left it at the 1.0 the expansion starts on.
        layer->timeLine()->setChannelBaseValue(core::TimeKeyType_Opacity, 0, 0.5f);
        QVERIFY2(nearly(worldAt(root, *layer, 0), 0.5f),
                 "[1] a 50% layer's world opacity is 0.5");
        QVERIFY2(nearly(worldAt(root, *layer, 30), 0.5f),
                 "[1] a static 50% layer stays 0.5 over time");

        // [2] 0% is invisible, not "the smallest non-opaque value".
        layer->timeLine()->setChannelBaseValue(core::TimeKeyType_Opacity, 0, 0.0f);
        QVERIFY2(nearly(worldAt(root, *layer, 0), 0.0f), "[2] a 0% layer's world opacity is 0");

        // [3] A folder's opacity is the only way it reaches its children: the child
        // at 100% under a 50% folder is 0.5.
        layer->timeLine()->setChannelBaseValue(core::TimeKeyType_Opacity, 0, 1.0f);
        folder->timeLine()->setChannelBaseValue(core::TimeKeyType_Opacity, 0, 0.5f);
        QVERIFY2(nearly(worldAt(root, *layer, 0), 0.5f),
                 "[3] a 50% folder halves its child's world opacity");

        // [4] Nested opacities multiply: the child carries its own 0.5 as well.
        layer->timeLine()->setChannelBaseValue(core::TimeKeyType_Opacity, 0, 0.5f);
        QVERIFY2(nearly(worldAt(root, *layer, 0), 0.25f),
                 "[4] nested opacities multiply (0.5 x 0.5 = 0.25)");

        // [5] A folder's ANIMATED opacity changes the child per frame; the child has
        // no keys at all, so this can only come from the folder's sampled value.
        folder->timeLine()->setChannelBaseValue(core::TimeKeyType_Opacity, 0, 1.0f);
        core::ChannelTrack* folderOpacity =
            folder->timeLine()->channelTrack(core::TimeKeyType_Opacity, 0);
        QVERIFY2(folderOpacity != nullptr, "[5] the folder owns an opacity channel track");
        folderOpacity->insertKey(0, 1.0f);
        folderOpacity->insertKey(10, 0.25f);
        QVERIFY2(nearly(worldAt(root, *layer, 0), 0.5f),
                 "[5] frame 0: the child is 0.5 (folder 1 x layer 0.5)");
        QVERIFY2(nearly(worldAt(root, *layer, 10), 0.125f),
                 "[5] frame 10: the child follows the folder (0.25 x 0.5)");
        // A frame between the keys is between the values.
        const float middle = worldAt(root, *layer, 5);
        QVERIFY2(middle > 0.125f && middle < 0.5f,
                 "[5] an in-between frame interpolates the folder's value");
        folderOpacity->clearKeys();

        // [6] The same value through an EXPLICIT key at the playhead, which is the
        // other storage the channel track carries (an animated property).
        folder->timeLine()->setChannelBaseValue(core::TimeKeyType_Opacity, 0, 1.0f);
        core::ChannelTrack* track =
            layer->timeLine()->channelTrack(core::TimeKeyType_Opacity, 0);
        QVERIFY2(track != nullptr, "[6] the layer owns an opacity channel track");
        track->insertKey(0, 0.75f);
        QVERIFY2(nearly(worldAt(root, *layer, 0), 0.75f),
                 "[6] an explicit opacity key is the world value");
        track->clearKeys();
    }
};

QTEST_GUILESS_MAIN(TestOpacityWorld)
#include "opacity_world.moc"
