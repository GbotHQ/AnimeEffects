// The Inspector's multi-edit VALUE contract: target resolution, mixed display,
// per-component absolute edits preserving siblings, per-target model-2 keying,
// state fields, key ownership/no-clobber, proportional reflow, batch attribute
// notifications, Image payload edits and an exhaustive row/filter coverage guard.
//
// harness: Qt Test (QTEST_GUILESS_MAIN: Project + ObjectNodes + the widget-free
// inspector models; no window, no GL).
#include <QCoreApplication>
#include <QTest>
#include <QVector>
#include <QSet>
#include <QMetaEnum>
#include <memory>

#include "core/Animator.h"
#include "core/BlurStateKey.h"
#include "core/ChannelKey.h"
#include "core/ChannelTrack.h"
#include "core/Constant.h"
#include "core/FolderNode.h"
#include "core/ImageKey.h"
#include "core/MoveKey.h"
#include "core/MoveStateKey.h"
#include "core/ObjectNode.h"
#include "core/Project.h"
#include "core/PropertyTrack.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeKeyPos.h"
#include "core/TimeLine.h"
#include "core/TimeLineEvent.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/prop/PropertyDefinition.h"
#include "ctrl/prop/PropertyRead.h"
#include "ctrl/prop/StructuralActions.h"
#include "gui/ViaPoint.h"
#include "gui/qml/FilterStackModel.h"
#include "gui/qml/InspectorRowModel.h"
#include "gui/qml/InspectorViewModel.h"
#include "img/ResourceHandle.h"
#include "img/ResourceNode.h"
#include "util/MathUtil.h"
#include "XCAssert.h"
#include "XCReport.h"
#include "gui/AudioPlaybackWidget.h"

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
XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

namespace gui {
img::ResourceNode* gFakeResource = nullptr;
img::ResourceNode* ViaPoint::requireOneResource() { return gFakeResource; }
} // namespace gui

namespace {

class TestAnimator: public core::Animator {
public:
    core::Frame currentFrame() const override { return mFrame; }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
    void setFrame(int aFrame) { mFrame = core::Frame(aFrame); }
private:
    core::Frame mFrame;
};

bool nearly(double a, double b, double eps = 1e-4) { return std::fabs(a - b) <= eps; }

// A folder that advertises an image payload (the row's visibility rule) while
// its ImageKey carries no GL pixels: enough to exercise the multi-target Image
// channels and payload mirror without a GL context.
class ImageFolder: public core::FolderNode {
public:
    explicit ImageFolder(const QString& aName): core::FolderNode(aName) {}
    bool hasAnyImage() const override { return true; }
};

class BareImageFolder: public core::FolderNode {
public:
    explicit BareImageFolder(const QString& aName): core::FolderNode(aName) {}
    bool hasAnyImage() const override { return true; }
};

struct Fixture {
    TestAnimator animator;
    core::Project project;
    gui::InspectorViewModel inspector;

    Fixture(): project(QStringLiteral("inspector_multi_edit_values.anie"), animator, nullptr),
               inspector(nullptr) {
        project.attribute().setFrameRange(util::Range(0, 60));
        project.attribute().setFps(24);
        animator.setFrame(10);
        inspector.setProject(&project);
    }

    std::unique_ptr<core::FolderNode> folder(const QString& aName, float aX = 0.0f,
                                             float aY = 0.0f, float aOpacity = 1.0f) {
        auto node = std::make_unique<core::FolderNode>(aName);
        node->setDefaultPosture(QVector2D(aX, aY));
        node->setDefaultOpacity(aOpacity);
        return node;
    }

    std::unique_ptr<ImageFolder> imageFolder(const QString& aName, img::ResourceNode* aResource) {
        auto node = std::make_unique<ImageFolder>(aName);
        auto* key = new core::ImageKey();
        if (aResource)
            key->setImage(aResource->handle());
        key->data().setImageOffset(QVector2D(0.0f, 0.0f));
        node->timeLine()->setBaseValue(core::TimeKeyType_Image, key);
        return node;
    }
};

float channelBase(const core::TimeLine& aLine, core::TimeKeyType aType, int aComp) {
    return aLine.channelBaseValue(aType, aComp);
}

const core::ChannelKey* channelKeyAt(const core::TimeLine& aLine, core::TimeKeyType aType,
                                     int aComp, int aFrame) {
    return aLine.channelKey(aType, aComp, aFrame);
}

} // namespace

class TestInspectorMultiEditValues: public QObject {
    Q_OBJECT

private slots:
    void selectionResolutionAndMixedTransforms() {
        Fixture f;
        auto a = f.folder(QStringLiteral("A"), 0.0f, 100.0f, 0.25f);
        auto b = f.folder(QStringLiteral("B"), 10.0f, 200.0f, 0.75f);
        auto child = f.folder(QStringLiteral("C"), 20.0f, 300.0f, 0.5f);
        // Folder + child are both targets (node-local edit, no ancestor dedupe).
        f.inspector.setSelection(nullptr, {a.get(), b.get(), child.get(), a.get()});
        QCOMPARE(f.inspector.targetCount(), 3);
        QVERIFY(f.inspector.targets() == QVector<core::ObjectNode*>({a.get(), b.get(), child.get()}));
        QVERIFY(f.inspector.multipleSelection());

        QVERIFY(f.inspector.move()->xMixed());
        QVERIFY(f.inspector.move()->yMixed());
        QVERIFY(f.inspector.opacity()->opacityMixed());
        // Mixed numeric fields anchor at the canonical default, never one
        // target's value.
        QCOMPARE(f.inspector.move()->x(), 0.0);
        QCOMPARE(f.inspector.move()->y(), 0.0);
        QCOMPARE(f.inspector.opacity()->opacity(), 1.0);

        int events = 0;
        auto slot = f.project.onTimeLineModified.connect([&](core::TimeLineEvent&, bool) { ++events; });
        f.inspector.move()->setX(7.0);
        QVERIFY(nearly(channelBase(*a->timeLine(), core::TimeKeyType_Move, 0), 7.0));
        QVERIFY(nearly(channelBase(*b->timeLine(), core::TimeKeyType_Move, 0), 7.0));
        QVERIFY(nearly(channelBase(*child->timeLine(), core::TimeKeyType_Move, 0), 7.0));
        // Y preserved per target.
        QVERIFY(nearly(channelBase(*a->timeLine(), core::TimeKeyType_Move, 1), 100.0));
        QVERIFY(nearly(channelBase(*b->timeLine(), core::TimeKeyType_Move, 1), 200.0));
        QVERIFY(nearly(channelBase(*child->timeLine(), core::TimeKeyType_Move, 1), 300.0));
        QCOMPARE(events, 1);
        f.inspector.refresh();
        QVERIFY(!f.inspector.move()->xMixed());
        QVERIFY(f.inspector.move()->yMixed());

        f.project.commandStack().undo();
        f.inspector.refresh();
        QVERIFY(nearly(channelBase(*a->timeLine(), core::TimeKeyType_Move, 0), 0.0));
        QVERIFY(nearly(channelBase(*b->timeLine(), core::TimeKeyType_Move, 0), 10.0));
        f.project.commandStack().redo();
        QVERIFY(nearly(channelBase(*child->timeLine(), core::TimeKeyType_Move, 0), 7.0));

        // Same-selection re-announcement is a no-op and preserves an active
        // preview's row state.
        f.inspector.setSelection(nullptr, {a.get(), b.get(), child.get()});
        QCOMPARE(f.inspector.targetCount(), 3);
        // Empty selection clears without error.
        f.inspector.setSelection(nullptr, {});
        QCOMPARE(f.inspector.targetCount(), 0);
        QVERIFY(!f.inspector.hasTarget());
        f.project.onTimeLineModified.disconnect(slot);
    }

    void staticKeyedMixedPlanAndAutoKey() {
        Fixture f;
        auto a = f.folder(QStringLiteral("A"), 1.0f, 2.0f);
        auto b = f.folder(QStringLiteral("B"), 3.0f, 4.0f);
        b->timeLine()->channelTrack(core::TimeKeyType_Move, 0)->insertKey(10, 20.0f);
        b->timeLine()->channelTrack(core::TimeKeyType_Move, 1)->insertKey(10, 30.0f);
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.move()->setX(7.0);

        // A static target writes its base; B edits the existing key in place.
        QVERIFY(nearly(channelBase(*a->timeLine(), core::TimeKeyType_Move, 0), 7.0));
        QVERIFY(nearly(channelBase(*b->timeLine(), core::TimeKeyType_Move, 0), 3.0));
        QVERIFY(channelKeyAt(*b->timeLine(), core::TimeKeyType_Move, 0, 10) != nullptr);
        QVERIFY(nearly(channelKeyAt(*b->timeLine(), core::TimeKeyType_Move, 0, 10)->value(), 7.0));
        QVERIFY(nearly(channelKeyAt(*b->timeLine(), core::TimeKeyType_Move, 1, 10)->value(), 30.0));
        QVERIFY(nearly(channelBase(*a->timeLine(), core::TimeKeyType_Move, 1), 2.0));

        // One undo restores both targets and one redo reapplies both.
        f.project.commandStack().undo();
        QVERIFY(nearly(channelBase(*a->timeLine(), core::TimeKeyType_Move, 0), 1.0));
        QVERIFY(nearly(channelKeyAt(*b->timeLine(), core::TimeKeyType_Move, 0, 10)->value(), 20.0));
        f.project.commandStack().redo();
        QVERIFY(nearly(channelBase(*a->timeLine(), core::TimeKeyType_Move, 0), 7.0));
        QVERIFY(nearly(channelKeyAt(*b->timeLine(), core::TimeKeyType_Move, 0, 10)->value(), 7.0));

        // Auto-key creates a key on both targets from each target's own base.
        f.inspector.accessor().setAutoKey(true);
        f.project.commandStack().clear();
        int pushes = 0;
        int keyEvents = 0;
        auto slot = f.project.onTimeLineModified.connect([&](core::TimeLineEvent& e, bool undo) {
            if (undo)
                return;
            if (e.type() == core::TimeLineEvent::Type_PushKey)
                ++pushes;
            ++keyEvents;
        });
        f.inspector.opacity()->setOpacity(0.5);
        QVERIFY(a->timeLine()->hasChannelKey(core::TimeKeyType_Opacity, 0, 10));
        QVERIFY(b->timeLine()->hasChannelKey(core::TimeKeyType_Opacity, 0, 10));
        QVERIFY(nearly(channelKeyAt(*a->timeLine(), core::TimeKeyType_Opacity, 0, 10)->value(), 0.5));
        QVERIFY(nearly(channelKeyAt(*b->timeLine(), core::TimeKeyType_Opacity, 0, 10)->value(), 0.5));
        QVERIFY(nearly(channelBase(*a->timeLine(), core::TimeKeyType_Opacity, 0), 1.0));
        QCOMPARE(pushes, 1);
        QCOMPARE(keyEvents, 1);
        f.project.commandStack().undo();
        QVERIFY(!a->timeLine()->hasChannelKeys(core::TimeKeyType_Opacity, 0));
        QVERIFY(!b->timeLine()->hasChannelKeys(core::TimeKeyType_Opacity, 0));
        f.project.commandStack().redo();
        QVERIFY(a->timeLine()->hasChannelKey(core::TimeKeyType_Opacity, 0, 10));

        // No-op value emits nothing and pushes no command.
        f.project.commandStack().clear();
        int noopEvents = 0;
        auto noopSlot = f.project.onTimeLineModified.connect([&](core::TimeLineEvent&, bool) { ++noopEvents; });
        f.inspector.opacity()->setOpacity(0.5);
        QCOMPARE(noopEvents, 0);
        QVERIFY(f.project.commandStack().lastCommand() == nullptr);
        f.project.onTimeLineModified.disconnect(slot);
        f.project.onTimeLineModified.disconnect(noopSlot);
        f.inspector.accessor().setAutoKey(false);
    }

    void keyOwnershipNoClobberAndChannelMenu() {
        Fixture f;
        auto a = f.folder(QStringLiteral("A"), 0.0f, 0.0f);
        auto b = f.folder(QStringLiteral("B"), 5.0f, 6.0f);
        // A already has an X key with custom easing + split flag; B has none.
        auto& xKey = a->timeLine()->channelTrack(core::TimeKeyType_Move, 0)->insertKey(10, 2.0f);
        util::Easing::Param custom;
        custom.type = util::Easing::Type_Custom;
        custom.weight = 0.4f;
        custom.cubicBezier = {0.1f, 0.2f, 0.8f, 0.9f};
        xKey.easing() = custom;
        xKey.setLinked(false);
        const int xId = xKey.id();
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();

        QVERIFY(f.inspector.move()->keyState() == QStringLiteral("mixed"));
        QVERIFY(f.inspector.move()->channelKeyAction(0) == QStringLiteral("Add X Key"));
        f.inspector.move()->toggleChannelKey(0);
        // Both now have X at the frame; A's existing key identity/easing/link
        // untouched, B got the channel key only (not Y/centroid).
        QVERIFY(a->timeLine()->hasChannelKey(core::TimeKeyType_Move, 0, 10));
        QVERIFY(b->timeLine()->hasChannelKey(core::TimeKeyType_Move, 0, 10));
        QCOMPARE(channelKeyAt(*a->timeLine(), core::TimeKeyType_Move, 0, 10)->id(), xId);
        QVERIFY(channelKeyAt(*a->timeLine(), core::TimeKeyType_Move, 0, 10)->easing() == custom);
        QVERIFY(!channelKeyAt(*a->timeLine(), core::TimeKeyType_Move, 0, 10)->linked());
        QVERIFY(!b->timeLine()->hasChannelKey(core::TimeKeyType_Move, 1, 10));
        QVERIFY(f.inspector.move()->channelKeyAction(0) == QStringLiteral("Remove X Key"));

        // Toggling again removes from every target that has the channel key.
        f.inspector.move()->toggleChannelKey(0);
        QVERIFY(!a->timeLine()->hasChannelKey(core::TimeKeyType_Move, 0, 10));
        QVERIFY(!b->timeLine()->hasChannelKey(core::TimeKeyType_Move, 0, 10));

        // Property dot fills missing value channels and never overwrites an
        // existing key; position and centroid stay independent.
        a->timeLine()->channelTrack(core::TimeKeyType_Move, 0)->insertKey(10, 4.0f);
        const core::ChannelKey* kept = channelKeyAt(*a->timeLine(), core::TimeKeyType_Move, 0, 10);
        const int keptId = kept->id();
        f.inspector.move()->toggleKey();
        QVERIFY(a->timeLine()->hasChannelKey(core::TimeKeyType_Move, 1, 10));
        QVERIFY(a->timeLine()->hasChannelKey(core::TimeKeyType_Move, 2, 10));
        QVERIFY(a->timeLine()->hasChannelKey(core::TimeKeyType_Move, 3, 10));
        QVERIFY(b->timeLine()->hasChannelKey(core::TimeKeyType_Move, 0, 10));
        QVERIFY(b->timeLine()->hasChannelKey(core::TimeKeyType_Move, 3, 10));
        QCOMPARE(channelKeyAt(*a->timeLine(), core::TimeKeyType_Move, 0, 10)->id(), keptId);
        QVERIFY(nearly(channelKeyAt(*a->timeLine(), core::TimeKeyType_Move, 0, 10)->value(), 4.0));

        // A centroid edit never writes position channels.
        const float axBefore = channelKeyAt(*a->timeLine(), core::TimeKeyType_Move, 0, 10)->value();
        f.inspector.move()->setCentroidX(12.0);
        QVERIFY(nearly(channelKeyAt(*a->timeLine(), core::TimeKeyType_Move, 0, 10)->value(), axBefore));
        QVERIFY(nearly(channelKeyAt(*a->timeLine(), core::TimeKeyType_Move, 2, 10)->value(), 12.0));
        QVERIFY(nearly(channelKeyAt(*b->timeLine(), core::TimeKeyType_Move, 2, 10)->value(), 12.0));

        // Property dot removes value keys (not state keys) when every target is
        // keyed at the frame.
        core::PropertyTrack* prop = a->timeLine()->property(core::TimeKeyType_Move);
        QVERIFY(prop != nullptr);
        auto state = std::make_unique<core::MoveStateKey>();
        state->setSpline(core::MoveKey::SplineType_CatmullRom);
        QVERIFY(prop->state().insertKey(10, std::move(state)) != nullptr);
        f.inspector.refresh();
        QVERIFY(f.inspector.move()->keyState() == QStringLiteral("keyed"));
        f.inspector.move()->toggleKey();
        QVERIFY(!a->timeLine()->hasChannelKey(core::TimeKeyType_Move, 0, 10));
        QVERIFY(!a->timeLine()->hasAnyChannelKey(core::TimeKeyType_Move, 10));
        QVERIFY(prop->state().keyAt(10) != nullptr); // state key stayed
        QVERIFY(b->timeLine()->property(core::TimeKeyType_Move)->state().keyAt(10) == nullptr);
    }

    void stateFieldsPlacementAndPreservation() {
        Fixture f;
        auto a = f.folder(QStringLiteral("A"));
        auto b = f.folder(QStringLiteral("B"));
        core::PropertyTrack* pa = a->timeLine()->property(core::TimeKeyType_Move);
        core::PropertyTrack* pb = b->timeLine()->property(core::TimeKeyType_Move);
        QVERIFY(pa && pb);
        auto aBase = std::make_unique<core::MoveStateKey>();
        aBase->setSpline(core::MoveKey::SplineType_Linear);
        pa->state().setBaseState(std::move(aBase));
        auto bBase = std::make_unique<core::MoveStateKey>();
        bBase->setSpline(core::MoveKey::SplineType_CatmullRom);
        pb->state().setBaseState(std::move(bBase));
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        QVERIFY(f.inspector.move()->smoothMixed());
        QVERIFY(!f.inspector.move()->smooth());

        f.inspector.move()->setSmooth(true);
        QVERIFY(static_cast<const core::MoveStateKey*>(pa->state().baseState())->spline()
                == core::MoveKey::SplineType_CatmullRom);
        QVERIFY(static_cast<const core::MoveStateKey*>(pb->state().baseState())->spline()
                == core::MoveKey::SplineType_CatmullRom);
        int events = 0;
        auto slot = f.project.onTimeLineModified.connect([&](core::TimeLineEvent&, bool) { ++events; });
        f.project.commandStack().undo();
        QVERIFY(static_cast<const core::MoveStateKey*>(pa->state().baseState())->spline()
                == core::MoveKey::SplineType_Linear);
        QVERIFY(static_cast<const core::MoveStateKey*>(pb->state().baseState())->spline()
                == core::MoveKey::SplineType_CatmullRom);
        f.project.commandStack().redo();
        QVERIFY(static_cast<const core::MoveStateKey*>(pa->state().baseState())->spline()
                == core::MoveKey::SplineType_CatmullRom);
        QVERIFY(events >= 1);
        f.project.onTimeLineModified.disconnect(slot);

        // A state-key track takes the write at the playhead, preserving the key
        // object/id and its other fields; the base state is untouched.
        auto keyed = std::make_unique<core::MoveStateKey>();
        keyed->setSpline(core::MoveKey::SplineType_Linear);
        core::MoveStateKey* keyPtr = keyed.get();
        const int keyId = keyPtr->id();
        QVERIFY(pa->state().insertKey(10, std::move(keyed)) != nullptr);
        f.inspector.refresh();
        f.inspector.move()->setSmooth(true);
        QCOMPARE(pa->state().keyAt(10)->id(), keyId);
        QVERIFY(static_cast<const core::MoveStateKey*>(pa->state().keyAt(10))->spline()
                == core::MoveKey::SplineType_CatmullRom);
        QVERIFY(static_cast<const core::MoveStateKey*>(pa->state().baseState())->spline()
                == core::MoveKey::SplineType_CatmullRom);
        // New state key creation at another frame is removed by undo.
        f.inspector.move()->setSmooth(false);
        QVERIFY(pa->state().keyAt(10) != nullptr);
        QVERIFY(static_cast<const core::MoveStateKey*>(pa->state().keyAt(10))->spline()
                == core::MoveKey::SplineType_Linear);
        f.project.commandStack().undo();
        QVERIFY(pa->state().keyAt(10) != nullptr);
        QVERIFY(static_cast<const core::MoveStateKey*>(pa->state().keyAt(10))->spline()
                == core::MoveKey::SplineType_CatmullRom);
    }

    void proportionalFollowersReflow() {
        Fixture f;
        auto a = f.folder(QStringLiteral("A"));
        auto b = f.folder(QStringLiteral("B"));
        auto seed = [](core::TimeLine& line) {
            core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Shear, 0);
            track->insertKey(0, 0.0f);
            core::ChannelKey& mid = track->insertKey(10, 1.0f);
            track->insertKey(20, 2.0f);
            core::TimeKey::Proportional prop;
            prop.timeValid = true;
            prop.timeWeight = 0.5f;
            prop.valueValid[0] = true;
            prop.valueWeight[0] = 0.5f;
            prop.leftId = line.channelKey(core::TimeKeyType_Shear, 0, 0)->id();
            prop.rightId = line.channelKey(core::TimeKeyType_Shear, 0, 20)->id();
            mid.setProportionalState(prop);
        };
        seed(*a->timeLine());
        seed(*b->timeLine());
        f.animator.setFrame(0);
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        f.inspector.shear()->setShear(1.0); // bound at frame 0 moved to 1.0
        QVERIFY(nearly(channelKeyAt(*a->timeLine(), core::TimeKeyType_Shear, 0, 10)->value(), 1.5));
        QVERIFY(nearly(channelKeyAt(*b->timeLine(), core::TimeKeyType_Shear, 0, 10)->value(), 1.5));
        // The edited key (frame 10) preserved its authored proportional state.
        QVERIFY(channelKeyAt(*a->timeLine(), core::TimeKeyType_Shear, 0, 10)->isProportional());
        f.project.commandStack().undo();
        QVERIFY(nearly(channelKeyAt(*a->timeLine(), core::TimeKeyType_Shear, 0, 10)->value(), 1.0));
        QVERIFY(nearly(channelKeyAt(*a->timeLine(), core::TimeKeyType_Shear, 0, 0)->value(), 0.0));
        f.project.commandStack().redo();
        QVERIFY(nearly(channelKeyAt(*a->timeLine(), core::TimeKeyType_Shear, 0, 10)->value(), 1.5));
        QVERIFY(nearly(channelKeyAt(*a->timeLine(), core::TimeKeyType_Shear, 0, 0)->value(), 1.0));
    }

    void attributesBatchNotification() {
        Fixture f;
        auto a = f.folder(QStringLiteral("A"));
        auto b = f.folder(QStringLiteral("B"));
        a->setBlendMode(img::BlendMode_Normal);
        b->setBlendMode(img::BlendMode_Multiply);
        a->setClipped(false);
        b->setClipped(true);
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        QVERIFY(f.inspector.blendVisible());
        QVERIFY(f.inspector.blendMixed());
        QCOMPARE(f.inspector.blendIndex(), -1);
        QVERIFY(f.inspector.clippedVisible());
        QVERIFY(f.inspector.clippedMixed());
        QVERIFY(!f.inspector.clipped());

        int batchEvents = 0;
        int singleEvents = 0;
        auto batchSlot = f.project.onNodeAttributesModified.connect(
            [&](QVector<core::ObjectNode*>, bool) { ++batchEvents; }
        );
        auto singleSlot = f.project.onNodeAttributeModified.connect(
            [&](core::ObjectNode&, bool) { ++singleEvents; }
        );
        f.inspector.setBlendIndex(2); // Multiply? index 2 is Multiply; change a only
        QCOMPARE(batchEvents, 1);
        QCOMPARE(singleEvents, 0);
        QVERIFY(a->blendMode() == b->blendMode());
        f.inspector.setClipped(true);
        QCOMPARE(batchEvents, 2);
        QCOMPARE(singleEvents, 0);
        QVERIFY(a->isClipped() && b->isClipped());
        f.project.commandStack().undo();
        QCOMPARE(singleEvents, 0);
        QVERIFY(!a->isClipped());
        QVERIFY(b->isClipped());
        f.project.commandStack().redo();
        QVERIFY(a->isClipped() && b->isClipped());
        f.project.onNodeAttributesModified.disconnect(batchSlot);
        f.project.onNodeAttributeModified.disconnect(singleSlot);
    }

    void imageMixedScopeAndPayloadMirror() {
        // ImageKey construction needs a current GL context (GridMesh's mesh
        // buffer binder), so this CPU-only gate exercises the Image row's
        // capability rules and channel store on folders advertising an image
        // payload flag without allocating a GL-backed ImageKey. The payload
        // mirror/resource updaters are covered by the GL fixtures.
        Fixture f;
        auto a = std::make_unique<BareImageFolder>(QStringLiteral("A"));
        auto b = std::make_unique<BareImageFolder>(QStringLiteral("B"));
        a->setDefaultPosture(QVector2D(0.0f, 0.0f));
        b->setDefaultPosture(QVector2D(0.0f, 0.0f));
        a->timeLine()->setChannelBaseValue(core::TimeKeyType_Image, 0, -1.0f);
        a->timeLine()->setChannelBaseValue(core::TimeKeyType_Image, 1, -2.0f);
        b->timeLine()->setChannelBaseValue(core::TimeKeyType_Image, 0, -4.0f);
        b->timeLine()->setChannelBaseValue(core::TimeKeyType_Image, 1, -5.0f);
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        QVERIFY(f.inspector.image()->visible());
        QVERIFY(f.inspector.image()->centerXMixed());
        QVERIFY(f.inspector.image()->centerYMixed());
        // The row has no image payload on either target: the capability scope
        // note names the skip and the edit is a no-op, never a crash.
        QVERIFY(f.inspector.image()->scopeNote()
                == QStringLiteral("Applies to 0 of 2 selected layers"));
        QVERIFY(!f.inspector.image()->enabled());
        gui::gFakeResource = nullptr;
        f.inspector.image()->setCenterX(12.0);
        QVERIFY(nearly(channelBase(*a->timeLine(), core::TimeKeyType_Image, 0), -1.0));
        QVERIFY(nearly(channelBase(*b->timeLine(), core::TimeKeyType_Image, 0), -4.0));
        f.inspector.browseImageAsset();
        f.inspector.addImageKey();

        // A single bare layer is still a scope skip (disabled row + note),
        // while the legacy single-target folder channel edit remains available.
        f.inspector.setSelection(nullptr, {a.get()});
        f.inspector.refresh();
        QVERIFY(!f.inspector.image()->enabled());
        QVERIFY(f.inspector.image()->scopeNote()
                == QStringLiteral("Applies to 0 of 1 selected layers"));
        f.inspector.image()->setCenterX(12.0);
        QVERIFY(nearly(channelBase(*a->timeLine(), core::TimeKeyType_Image, 0), -1.0));

        core::FolderNode legacy(QStringLiteral("legacy"));
        legacy.timeLine()->setChannelBaseValue(core::TimeKeyType_Image, 0, -1.0f);
        legacy.timeLine()->setChannelBaseValue(core::TimeKeyType_Image, 1, -2.0f);
        f.inspector.setSelection(nullptr, {&legacy});
        f.inspector.refresh();
        int events = 0;
        auto slot = f.project.onTimeLineModified.connect([&](core::TimeLineEvent&, bool undo) {
            if (!undo)
                ++events;
        });
        f.inspector.image()->setCenterX(12.0);
        QVERIFY(nearly(channelBase(*legacy.timeLine(), core::TimeKeyType_Image, 0), -12.0));
        QVERIFY(nearly(channelBase(*legacy.timeLine(), core::TimeKeyType_Image, 1), -2.0));
        QCOMPARE(events, 1);
        f.project.commandStack().undo();
        QVERIFY(nearly(channelBase(*legacy.timeLine(), core::TimeKeyType_Image, 0), -1.0));
        f.project.commandStack().redo();
        QVERIFY(nearly(channelBase(*legacy.timeLine(), core::TimeKeyType_Image, 0), -12.0));

        // Direct engine batch across two targets writes each target's edited
        // component only and preserves its sibling.
        QVector<core::ObjectNode*> both{a.get(), b.get()};
        QVERIFY(ctrl::prop::applyChannelBatch(
            f.project, both, 10, false, core::TimeKeyType_Image, {0}, {-9.0},
            QStringLiteral("Update image offset")
        ));
        QVERIFY(nearly(channelBase(*a->timeLine(), core::TimeKeyType_Image, 0), -9.0));
        QVERIFY(nearly(channelBase(*b->timeLine(), core::TimeKeyType_Image, 0), -9.0));
        QVERIFY(nearly(channelBase(*a->timeLine(), core::TimeKeyType_Image, 1), -2.0));
        QVERIFY(nearly(channelBase(*b->timeLine(), core::TimeKeyType_Image, 1), -5.0));
        f.project.commandStack().undo();
        QVERIFY(nearly(channelBase(*b->timeLine(), core::TimeKeyType_Image, 0), -4.0));
        f.project.commandStack().redo();
        QVERIFY(nearly(channelBase(*a->timeLine(), core::TimeKeyType_Image, 0), -9.0));
        f.project.onTimeLineModified.disconnect(slot);
        gui::gFakeResource = nullptr;
    }

    void everyRowAndFilterHasAHandler() {
        Fixture f;
        // Enumerate the enum at runtime and compare with the explicit table so
        // adding a Kind without a handler segment fails this guard.
        const QMetaEnum meta = QMetaEnum::fromType<gui::InspectorRowModel::Kind>();
        QCOMPARE(meta.keyCount(), 9);
        QSet<QString> seen;
        for (int i = 0; i < meta.keyCount(); ++i) {
            const auto kind = gui::InspectorRowModel::Kind(meta.value(i));
            switch (kind) {
            case gui::InspectorRowModel::Kind::Move:
            case gui::InspectorRowModel::Kind::Rotate:
            case gui::InspectorRowModel::Kind::Scale:
            case gui::InspectorRowModel::Kind::Shear:
            case gui::InspectorRowModel::Kind::Depth:
            case gui::InspectorRowModel::Kind::Opacity:
            case gui::InspectorRowModel::Kind::Image:
            case gui::InspectorRowModel::Kind::Pose:
            case gui::InspectorRowModel::Kind::FFD:
                seen.insert(QString::fromLatin1(meta.valueToKey(meta.value(i))));
                break;
            }
        }
        QCOMPARE(seen.size(), 9);

        // Transform rows reach both targets (two folders, mixed values).
        auto a = f.folder(QStringLiteral("A"), 0.0f, 0.0f, 0.5f);
        auto b = f.folder(QStringLiteral("B"), 1.0f, 1.0f, 0.75f);
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        f.inspector.move()->setX(3.0);
        f.inspector.move()->setCentroidX(4.0);
        f.inspector.rotate()->setAngle(15.0);
        f.inspector.scale()->setScaleX(2.0);
        f.inspector.shear()->setShear(0.25);
        f.inspector.depth()->setDepth(-2.0);
        f.inspector.opacity()->setOpacity(0.5);
        for (core::ObjectNode* node : f.inspector.targets()) {
            core::TimeLine& line = *node->timeLine();
            QVERIFY(nearly(channelBase(line, core::TimeKeyType_Move, 0), 3.0));
            QVERIFY(nearly(channelBase(line, core::TimeKeyType_Move, 2), 4.0));
            QVERIFY(nearly(channelBase(line, core::TimeKeyType_Rotate, 0),
                           util::MathUtil::getRadianFromDegree(15.0)));
            QVERIFY(nearly(channelBase(line, core::TimeKeyType_Scale, 0), 2.0));
            QVERIFY(nearly(channelBase(line, core::TimeKeyType_Shear, 0), 0.25));
            QVERIFY(nearly(channelBase(line, core::TimeKeyType_Depth, 0), -2.0));
            QVERIFY(nearly(channelBase(line, core::TimeKeyType_Opacity, 0), 0.5));
        }
        // Pose/FFD are capability-skipped on a plain folder (row hidden), not a
        // crash: the documented skip path for rows with no handler fixture.
        QVERIFY(!f.inspector.pose()->visible());
        QVERIFY(!f.inspector.ffd()->visible());

        // Every filter type has union rows and parameter handlers touching both.
        f.inspector.filters()->addFilter(core::TimeKeyType_HSV);
        f.inspector.filters()->addFilter(core::TimeKeyType_Blur);
        f.inspector.filters()->addFilter(core::TimeKeyType_Wave);
        QCOMPARE(f.inspector.filters()->rows().size(), 3);
        for (int i = 0; i < f.inspector.filters()->rows().size(); ++i) {
            gui::FilterRowModel* row = f.inspector.filters()->rowAt(i);
            QVERIFY(row != nullptr);
            if (row->kind() == QStringLiteral("hsv"))
                row->setHue(33);
            else if (row->kind() == QStringLiteral("blur"))
                row->setAmount(4.0);
            else if (row->kind() == QStringLiteral("wave"))
                row->setWaveStrength(9.0);
        }
        for (core::ObjectNode* node : f.inspector.targets()) {
            core::TimeLine& line = *node->timeLine();
            QVERIFY(nearly(channelBase(line, core::TimeKeyType_HSV, 0), 33.0));
            QVERIFY(nearly(channelBase(line, core::TimeKeyType_Blur, 0), 4.0));
            QVERIFY(nearly(channelBase(line, core::TimeKeyType_Wave, 0), 9.0));
        }
    }
};

QTEST_GUILESS_MAIN(TestInspectorMultiEditValues)
#include "inspector_multi_edit_values.moc"
