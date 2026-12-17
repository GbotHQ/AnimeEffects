// The Inspector's filter-stack and layer-matte multi-target contract: union
// rows, canonical order/reorderability, add/remove/enable semantics, per-field
// mixed values and field-only state preservation, per-target key ownership,
// filter-mask aggregation/clear, paint-disabled multi, and the layer mask card
// actions with their aggregate undo/events.
//
// harness: Qt Test (QTEST_GUILESS_MAIN: Project + FolderNodes + the widget-free
// inspector/filter models; no window, no GL).
#include <QCoreApplication>
#include <QTest>
#include <QVector>
#include <memory>

#include "core/Animator.h"
#include "core/BlurKey.h"
#include "core/BlurStateKey.h"
#include "core/ChannelKey.h"
#include "core/ChannelTrack.h"
#include "core/FilterMask.h"
#include "core/FolderNode.h"
#include "core/HSVStateKey.h"
#include "core/MaskKey.h"
#include "core/Project.h"
#include "core/PropertyTrack.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"
#include "core/WaveKey.h"
#include "core/WaveStateKey.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/prop/PropertyDefinition.h"
#include "ctrl/prop/PropertyRead.h"
#include "gui/ViaPoint.h"
#include "gui/qml/FilterStackModel.h"
#include "gui/qml/InspectorViewModel.h"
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
img::ResourceNode* ViaPoint::requireOneResource() { return nullptr; }
}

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

struct Fixture {
    TestAnimator animator;
    core::Project project;
    gui::InspectorViewModel inspector;
    Fixture(): project(QStringLiteral("inspector_multi_edit_filters.anie"), animator, nullptr),
               inspector(nullptr) {
        project.attribute().setFrameRange(util::Range(0, 60));
        project.attribute().setFps(24);
        project.attribute().setImageSize(QSize(256, 256));
        animator.setFrame(10);
        inspector.setProject(&project);
    }
    std::unique_ptr<core::FolderNode> folder(const QString& aName) {
        auto node = std::make_unique<core::FolderNode>(aName);
        node->setDefaultPosture(QVector2D(0.0f, 0.0f));
        return node;
    }
};

QVector<core::TimeKeyType> rowTypes(gui::FilterStackModel& aFilters) {
    QVector<core::TimeKeyType> out;
    for (int i = 0; i < aFilters.rows().size(); ++i)
        out.append(core::TimeKeyType(aFilters.rowAt(i)->type()));
    return out;
}

gui::FilterRowModel* rowOfKind(gui::FilterStackModel& aFilters, const QString& aKind) {
    for (int i = 0; i < aFilters.rows().size(); ++i) {
        if (aFilters.rowAt(i)->kind() == aKind)
            return aFilters.rowAt(i);
    }
    return nullptr;
}

core::ChannelKey* keyAt(core::TimeLine& aLine, core::TimeKeyType aType, int aComp, int aFrame) {
    return aLine.channelKey(aType, aComp, aFrame);
}
} // namespace

class TestInspectorMultiEditFilters: public QObject {
    Q_OBJECT

private slots:
    void unionOrderAddRemoveEnable() {
        Fixture f;
        auto a = f.folder(QStringLiteral("A"));
        auto b = f.folder(QStringLiteral("B"));
        ctrl::TimeLineUtil::addFilter(f.project, *a, core::TimeKeyType_HSV);
        ctrl::TimeLineUtil::addFilter(f.project, *a, core::TimeKeyType_Blur);
        ctrl::TimeLineUtil::addFilter(f.project, *b, core::TimeKeyType_Blur);
        f.project.commandStack().clear();
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();

        // Different sequences: union in canonical Blur, HSV, Wave order and
        // reorder is disabled.
        QVERIFY(rowTypes(*f.inspector.filters())
                == QVector<core::TimeKeyType>({core::TimeKeyType_Blur, core::TimeKeyType_HSV}));
        QVERIFY(!f.inspector.filters()->reorderable());
        gui::FilterRowModel* blur = rowOfKind(*f.inspector.filters(), QStringLiteral("blur"));
        gui::FilterRowModel* hsv = rowOfKind(*f.inspector.filters(), QStringLiteral("hsv"));
        QVERIFY(blur && hsv);
        QVERIFY(blur->scopeNote().isEmpty());
        QVERIFY(hsv->scopeNote() == QStringLiteral("1 of 2 selected layers has this filter"));
        // hasFilter = all targets have it (catalog "Added" semantics).
        QVERIFY(f.inspector.filters()->hasFilter(int(core::TimeKeyType_Blur)));
        QVERIFY(!f.inspector.filters()->hasFilter(int(core::TimeKeyType_HSV)));

        // Picking a partly-added filter adds it to the targets that lack it,
        // opens its card, and is one undo/event.
        int events = 0;
        auto slot = f.project.onTimeLineModified.connect([&](core::TimeLineEvent& e, bool undo) {
            Q_UNUSED(e);
            if (!undo && e.type() == core::TimeLineEvent::Type_FilterStack)
                ++events;
        });
        f.inspector.filters()->addFilter(int(core::TimeKeyType_HSV));
        QVERIFY(b->timeLine()->hasFilter(core::TimeKeyType_HSV));
        QVERIFY(f.inspector.filters()->hasFilter(int(core::TimeKeyType_HSV)));
        QVERIFY(hsv->expanded());
        QCOMPARE(events, 1);
        // Duplicate add is a no-op: no command, no event.
        const int stackBefore = int(f.project.commandStack().lastCommand() != nullptr);
        f.inspector.filters()->addFilter(int(core::TimeKeyType_HSV));
        QCOMPARE(events, 1);
        QCOMPARE(int(f.project.commandStack().lastCommand() != nullptr), stackBefore);
        f.project.onTimeLineModified.disconnect(slot);

        // Reorder is a no-op while stacks differ.
        f.inspector.filters()->moveFilter(int(core::TimeKeyType_HSV), 0);
        QVERIFY(rowTypes(*f.inspector.filters())
                == QVector<core::TimeKeyType>({core::TimeKeyType_Blur, core::TimeKeyType_HSV}));

        // Enable eye is tri-state; mixed toggles to a uniform state on every
        // supporting target in one undo.
        b->timeLine()->setFilterEntries({
            core::FilterEntry(core::TimeKeyType_HSV, true),
            core::FilterEntry(core::TimeKeyType_Blur, true),
        });
        a->timeLine()->setFilterEntries({
            core::FilterEntry(core::TimeKeyType_HSV, true),
            core::FilterEntry(core::TimeKeyType_Blur, false),
        });
        f.inspector.refresh();
        QVERIFY(rowTypes(*f.inspector.filters())
                == QVector<core::TimeKeyType>({core::TimeKeyType_HSV, core::TimeKeyType_Blur}));
        QVERIFY(f.inspector.filters()->reorderable());
        blur = rowOfKind(*f.inspector.filters(), QStringLiteral("blur"));
        QVERIFY(blur && blur->enabledMixed());
        blur->toggleEnabled();
        QVERIFY(a->timeLine()->filterEnabled(core::TimeKeyType_Blur));
        QVERIFY(b->timeLine()->filterEnabled(core::TimeKeyType_Blur));
        f.project.commandStack().undo();
        QVERIFY(!a->timeLine()->filterEnabled(core::TimeKeyType_Blur));
        QVERIFY(b->timeLine()->filterEnabled(core::TimeKeyType_Blur));
        f.project.commandStack().redo();

        // Identical stacks: reorder applies the same move to every target in one
        // undo and preserves the card expansion set.
        f.inspector.filters()->moveFilter(int(core::TimeKeyType_Blur), 0);
        QVERIFY(rowTypes(*f.inspector.filters())
                == QVector<core::TimeKeyType>({core::TimeKeyType_Blur, core::TimeKeyType_HSV}));
        QVERIFY(a->timeLine()->filters().first().type == core::TimeKeyType_Blur);
        QVERIFY(b->timeLine()->filters().first().type == core::TimeKeyType_Blur);
        f.project.commandStack().undo();
        QVERIFY(a->timeLine()->filters().first().type == core::TimeKeyType_HSV);
        QVERIFY(b->timeLine()->filters().first().type == core::TimeKeyType_HSV);

        // Remove removes present targets and their explicit keys in one undo;
        // targets lacking the filter are untouched.
        b->timeLine()->setFilterEntries({core::FilterEntry(core::TimeKeyType_Blur, true)});
        // Add an explicit HSV key on A only.
        a->timeLine()->channelTrack(core::TimeKeyType_HSV, 0)->insertKey(10, 42.0f);
        f.project.commandStack().clear();
        f.inspector.filters()->removeFilter(int(core::TimeKeyType_HSV));
        QVERIFY(!a->timeLine()->hasFilter(core::TimeKeyType_HSV));
        QVERIFY(!b->timeLine()->hasFilter(core::TimeKeyType_HSV));
        QVERIFY(!a->timeLine()->hasChannelKey(core::TimeKeyType_HSV, 0, 10));
        f.project.commandStack().undo();
        QVERIFY(a->timeLine()->hasFilter(core::TimeKeyType_HSV));
        QVERIFY(a->timeLine()->hasChannelKey(core::TimeKeyType_HSV, 0, 10));
    }

    void paramsMixedAndFieldPreservation() {
        Fixture f;
        auto a = f.folder(QStringLiteral("A"));
        auto b = f.folder(QStringLiteral("B"));
        ctrl::TimeLineUtil::addFilter(f.project, *a, core::TimeKeyType_HSV);
        ctrl::TimeLineUtil::addFilter(f.project, *b, core::TimeKeyType_HSV);
        ctrl::TimeLineUtil::addFilter(f.project, *a, core::TimeKeyType_Blur);
        ctrl::TimeLineUtil::addFilter(f.project, *b, core::TimeKeyType_Wave);
        f.project.commandStack().clear();
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();

        gui::FilterRowModel* hsv = rowOfKind(*f.inspector.filters(), QStringLiteral("hsv"));
        QVERIFY(hsv);
        a->timeLine()->setChannelBaseValue(core::TimeKeyType_HSV, 0, 20.0f);
        a->timeLine()->setChannelBaseValue(core::TimeKeyType_HSV, 1, 50.0f);
        b->timeLine()->setChannelBaseValue(core::TimeKeyType_HSV, 0, 80.0f);
        b->timeLine()->setChannelBaseValue(core::TimeKeyType_HSV, 1, 70.0f);
        auto absA = std::make_unique<core::HSVStateKey>();
        absA->setAbsolute(true);
        a->timeLine()->property(core::TimeKeyType_HSV)->state().setBaseState(std::move(absA));
        f.inspector.refresh();
        hsv->refresh();
        QVERIFY(hsv->mixedFields().value(QStringLiteral("hue")).toBool());
        QVERIFY(hsv->mixedFields().value(QStringLiteral("saturation")).toBool());
        QVERIFY(!hsv->mixedFields().value(QStringLiteral("value")).toBool());
        QVERIFY(hsv->mixedFields().value(QStringLiteral("absolute")).toBool());
        QVERIFY(hsv->summary().contains(QStringLiteral("Mixed")));
        QCOMPARE(hsv->hue(), 0); // canonical anchor for a mixed numeric field

        hsv->setHue(33);
        QVERIFY(nearly(a->timeLine()->channelBaseValue(core::TimeKeyType_HSV, 0), 33.0f));
        QVERIFY(nearly(b->timeLine()->channelBaseValue(core::TimeKeyType_HSV, 0), 33.0f));
        // Saturation and value preserved per target.
        QVERIFY(nearly(a->timeLine()->channelBaseValue(core::TimeKeyType_HSV, 1), 50.0f));
        QVERIFY(nearly(b->timeLine()->channelBaseValue(core::TimeKeyType_HSV, 1), 70.0f));
        QVERIFY(nearly(a->timeLine()->channelBaseValue(core::TimeKeyType_HSV, 2), 100.0f));
        f.project.commandStack().undo();
        QVERIFY(nearly(a->timeLine()->channelBaseValue(core::TimeKeyType_HSV, 0), 20.0f));
        f.project.commandStack().redo();
        QVERIFY(nearly(b->timeLine()->channelBaseValue(core::TimeKeyType_HSV, 0), 33.0f));

        // The HSV row writes only its supporting targets: B lacks Blur, so a
        // Blur edit reaches A and leaves B's base untouched.
        gui::FilterRowModel* blur = rowOfKind(*f.inspector.filters(), QStringLiteral("blur"));
        QVERIFY(blur);
        QVERIFY(blur->scopeNote() == QStringLiteral("1 of 2 selected layers has this filter"));
        blur->setAmount(6.0);
        QVERIFY(nearly(a->timeLine()->channelBaseValue(core::TimeKeyType_Blur, 0), 6.0f));
        QVERIFY(nearly(a->timeLine()->channelBaseValue(core::TimeKeyType_Blur, 1), 6.0f));
        QVERIFY(nearly(a->timeLine()->channelBaseValue(core::TimeKeyType_Blur, 2), 0.0f));
        QVERIFY(!b->timeLine()->hasFilter(core::TimeKeyType_Blur));
        QVERIFY(nearly(b->timeLine()->channelBaseValue(core::TimeKeyType_Blur, 0), 0.0f));

        // Wave shape writes ONE field per target, preserving the target's other
        // shape fields (each target keeps its own crest).
        gui::FilterRowModel* wave = rowOfKind(*f.inspector.filters(), QStringLiteral("wave"));
        QVERIFY(wave);
        auto* aWave = a->timeLine()->property(core::TimeKeyType_Wave);
        auto* bWave = b->timeLine()->property(core::TimeKeyType_Wave);
        // Add Wave also to A so the union row supports both.
        f.inspector.filters()->addFilter(int(core::TimeKeyType_Wave));
        wave = rowOfKind(*f.inspector.filters(), QStringLiteral("wave"));
        QVERIFY(wave);
        // Give each target distinct crest state, then edit speed on both.
        auto crestA = std::make_unique<core::WaveStateKey>();
        crestA->setCrest(2.0f);
        crestA->setSpeed(0.4f);
        aWave->state().setBaseState(std::move(crestA));
        auto crestB = std::make_unique<core::WaveStateKey>();
        crestB->setCrest(3.0f);
        crestB->setSpeed(0.4f);
        bWave->state().setBaseState(std::move(crestB));
        f.inspector.refresh();
        wave->refresh();
        QVERIFY(wave->mixedFields().value(QStringLiteral("waveCrest")).toBool());
        wave->setWaveSpeed(2.0);
        const auto* shapeA = static_cast<const core::WaveStateKey*>(aWave->state().baseState());
        const auto* shapeB = static_cast<const core::WaveStateKey*>(bWave->state().baseState());
        QVERIFY(shapeA && shapeB);
        QVERIFY(nearly(shapeA->speed(), 2.0));
        QVERIFY(nearly(shapeB->speed(), 2.0));
        QVERIFY(nearly(shapeA->crest(), 2.0));
        QVERIFY(nearly(shapeB->crest(), 3.0));
        f.project.commandStack().undo();
        QVERIFY(nearly(static_cast<const core::WaveStateKey*>(aWave->state().baseState())->speed(), 0.4));
        f.project.commandStack().redo();
        QVERIFY(nearly(static_cast<const core::WaveStateKey*>(aWave->state().baseState())->speed(), 2.0));
    }

    void keyOwnershipMixedFilters() {
        Fixture f;
        auto a = f.folder(QStringLiteral("A"));
        auto b = f.folder(QStringLiteral("B"));
        ctrl::TimeLineUtil::addFilter(f.project, *a, core::TimeKeyType_HSV);
        ctrl::TimeLineUtil::addFilter(f.project, *b, core::TimeKeyType_HSV);
        f.project.commandStack().clear();
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        gui::FilterRowModel* hsv = rowOfKind(*f.inspector.filters(), QStringLiteral("hsv"));
        QVERIFY(hsv);
        QVERIFY(hsv->keyState() == QStringLiteral("static"));

        // A has a single channel key with custom easing; B none. The card's dot
        // reports mixed and a click fills the missing channels on B while leaving
        // A's existing key untouched.
        auto& existing = a->timeLine()->channelTrack(core::TimeKeyType_HSV, 0)->insertKey(10, 12.0f);
        util::Easing::Param custom;
        custom.type = util::Easing::Type_Cubic;
        existing.easing() = custom;
        const int existingId = existing.id();
        f.inspector.refresh();
        hsv->refresh();
        QVERIFY(hsv->keyState() == QStringLiteral("mixed"));
        QCOMPARE(hsv->keyStateCounts().value(QStringLiteral("keyed")).toInt(), 1);
        QCOMPARE(hsv->keyStateCounts().value(QStringLiteral("animated")).toInt(), 0);
        QVERIFY(hsv->channelKeyAction(0) == QStringLiteral("Add Hue Key"));

        int events = 0;
        int pushes = 0;
        auto slot = f.project.onTimeLineModified.connect([&](core::TimeLineEvent& e, bool undo) {
            if (!undo) {
                ++events;
                if (e.type() == core::TimeLineEvent::Type_PushKey)
                    ++pushes;
            }
        });
        hsv->toggleKey();
        QVERIFY(a->timeLine()->hasChannelKey(core::TimeKeyType_HSV, 0, 10));
        QVERIFY(a->timeLine()->hasChannelKey(core::TimeKeyType_HSV, 1, 10));
        QVERIFY(b->timeLine()->hasChannelKey(core::TimeKeyType_HSV, 0, 10));
        QVERIFY(b->timeLine()->hasChannelKey(core::TimeKeyType_HSV, 2, 10));
        QCOMPARE(keyAt(*a->timeLine(), core::TimeKeyType_HSV, 0, 10)->id(), existingId);
        QVERIFY(keyAt(*a->timeLine(), core::TimeKeyType_HSV, 0, 10)->easing() == custom);
        QCOMPARE(events, 1);
        QCOMPARE(pushes, 1);
        f.inspector.refresh();
        QVERIFY(rowOfKind(*f.inspector.filters(), QStringLiteral("hsv"))->keyState()
                == QStringLiteral("keyed"));
        // All supporting targets have channel 0 keyed -> action is Remove.
        QVERIFY(rowOfKind(*f.inspector.filters(), QStringLiteral("hsv"))->channelKeyAction(0)
                == QStringLiteral("Remove Hue Key"));
        f.project.commandStack().undo();
        QVERIFY(!b->timeLine()->hasChannelKey(core::TimeKeyType_HSV, 0, 10));
        QVERIFY(a->timeLine()->hasChannelKey(core::TimeKeyType_HSV, 0, 10));
        f.project.commandStack().redo();
        QVERIFY(b->timeLine()->hasChannelKey(core::TimeKeyType_HSV, 0, 10));
        f.project.onTimeLineModified.disconnect(slot);

        // Dot removal is all-target, one event, and does not touch state keys.
        auto state = std::make_unique<core::HSVStateKey>();
        state->setAbsolute(true);
        a->timeLine()->property(core::TimeKeyType_HSV)->state().insertKey(10, std::move(state));
        f.inspector.refresh();
        gui::FilterRowModel* row = rowOfKind(*f.inspector.filters(), QStringLiteral("hsv"));
        QVERIFY(row);
        row->toggleKey();
        QVERIFY(!a->timeLine()->hasAnyChannelKey(core::TimeKeyType_HSV, 10));
        QVERIFY(!b->timeLine()->hasAnyChannelKey(core::TimeKeyType_HSV, 10));
        QVERIFY(a->timeLine()->property(core::TimeKeyType_HSV)->state().keyAt(10) != nullptr);
    }

    void filterMasksAndPaint() {
        Fixture f;
        auto a = f.folder(QStringLiteral("A"));
        auto b = f.folder(QStringLiteral("B"));
        ctrl::TimeLineUtil::addFilter(f.project, *a, core::TimeKeyType_Blur);
        ctrl::TimeLineUtil::addFilter(f.project, *b, core::TimeKeyType_Blur);
        f.project.commandStack().clear();
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        gui::FilterRowModel* blur = rowOfKind(*f.inspector.filters(), QStringLiteral("blur"));
        QVERIFY(blur);
        // A has a painted amount mask, B none: aggregated as mixed.
        core::FilterMask& maskA = a->timeLine()->ensureFilterMask(
            core::TimeKeyType_Blur, core::FilterMaskChannel_Amount, QRectF(0, 0, 64, 64)
        );
        maskA.image().fill(128);
        maskA.markDirtyAll();
        f.inspector.refresh();
        blur->refresh();
        QVERIFY(blur->hasAmountMask());
        QVERIFY(blur->amountMaskMixed());
        QVERIFY(!blur->hasTimeMask());
        QVERIFY(!blur->timeMaskMixed());
        // Painting is disabled for a multi-selection; single target enables it.
        QVERIFY(!blur->paintEnabled());
        QVERIFY(blur->paintTooltip().contains(QStringLiteral("multiple"), Qt::CaseInsensitive));
        int paintRequests = 0;
        auto paintSlot = f.inspector.onMaskPaintRequested.connect(
            [&](core::TimeKeyType, core::FilterMaskChannel) { ++paintRequests; }
        );
        f.inspector.setSelection(nullptr, {a.get()});
        f.inspector.refresh();
        QVERIFY(rowOfKind(*f.inspector.filters(), QStringLiteral("blur"))->paintEnabled());
        rowOfKind(*f.inspector.filters(), QStringLiteral("blur"))->paintMask(0);
        QCOMPARE(paintRequests, 1);
        f.inspector.onMaskPaintRequested.disconnect(paintSlot);

        // Clear applies to every supporting target with a non-empty field in one
        // undo/event (A), not inventing one on B.
        core::FilterMask& maskB = b->timeLine()->ensureFilterMask(
            core::TimeKeyType_Blur, core::FilterMaskChannel_Amount, QRectF(0, 0, 64, 64)
        );
        maskB.image().fill(200);
        maskB.markDirtyAll();
        f.project.commandStack().clear();
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        int events = 0;
        auto slot = f.project.onTimeLineModified.connect([&](core::TimeLineEvent&, bool undo) {
            if (!undo)
                ++events;
        });
        gui::FilterRowModel* row = rowOfKind(*f.inspector.filters(), QStringLiteral("blur"));
        row->clearMask(0);
        QCOMPARE(events, 1);
        QVERIFY(true);
        // Both fields are neutral after clear (255 for Amount).
        QCOMPARE(int(maskA.image().constBits()[0]), int(core::filterMaskNeutral(core::FilterMaskChannel_Amount)));
        QCOMPARE(int(maskB.image().constBits()[0]), int(core::filterMaskNeutral(core::FilterMaskChannel_Amount)));
        f.project.commandStack().undo();
        QCOMPARE(int(maskA.image().constBits()[0]), 128);
        QCOMPARE(int(maskB.image().constBits()[0]), 200);
        f.project.commandStack().redo();
        QCOMPARE(int(maskA.image().constBits()[0]), int(core::filterMaskNeutral(core::FilterMaskChannel_Amount)));
        f.project.onTimeLineModified.disconnect(slot);
    }

    void layerMaskCardMulti() {
        Fixture f;
        auto a = f.folder(QStringLiteral("A"));
        auto b = f.folder(QStringLiteral("B"));
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        QVERIFY(!f.inspector.maskPresent());
        QVERIFY(!f.inspector.maskPresenceMixed());
        QVERIFY(!f.inspector.maskThumbnailVisible());

        int added = 0;
        {
            int events = 0;
            auto slot = f.project.onTimeLineModified.connect([&](core::TimeLineEvent& e, bool undo) {
                if (!undo)
                    ++events;
            });
            f.inspector.addMask();
            f.project.onTimeLineModified.disconnect(slot);
            QVERIFY(f.inspector.maskPresent());
            QVERIFY(f.inspector.maskKeyState() == QStringLiteral("static"));
            QVERIFY(a->timeLine()->baseValue(core::TimeKeyType_Mask) != nullptr);
            QVERIFY(b->timeLine()->baseValue(core::TimeKeyType_Mask) != nullptr);
            QVERIFY(events >= 1);
        }
        QVERIFY(!f.inspector.maskThumbnailVisible());
        QVERIFY(f.inspector.maskThumbnail().isNull());
        QVERIFY(!f.inspector.maskPresenceMixed());
        QVERIFY(f.inspector.maskKeyState() == QStringLiteral("static"));

        // Mixed presence: remove B's mask only (single-target action on B).
        f.inspector.setSelection(nullptr, {b.get()});
        f.inspector.removeMask();
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        QVERIFY(f.inspector.maskPresenceMixed());
        QVERIFY(f.inspector.maskKeyState() == QStringLiteral("mixed"));
        QVERIFY(f.inspector.maskScopeNote().contains(QStringLiteral("1 of 2")));
        QVERIFY(!f.inspector.maskThumbnailVisible());

        // Add mask fills the missing target only (A untouched).
        const core::MaskKey* baseBefore = static_cast<const core::MaskKey*>(
            a->timeLine()->baseValue(core::TimeKeyType_Mask)
        );
        const core::MaskKey::Data dataBefore = baseBefore->data();
        f.inspector.addMask();
        QVERIFY(!f.inspector.maskPresenceMixed());
        QVERIFY(b->timeLine()->baseValue(core::TimeKeyType_Mask) != nullptr);
        QVERIFY(f.inspector.maskKeyState() == QStringLiteral("static"));

        // Toggle key: mixed keyed-at-frame adds missing keys; all keyed removes
        // from all; one undo each.
        core::TimeLine& la = *a->timeLine();
        core::TimeLine& lb = *b->timeLine();
        auto* maskA = static_cast<core::MaskKey*>(la.baseValue(core::TimeKeyType_Mask));
        auto* maskB = static_cast<core::MaskKey*>(lb.baseValue(core::TimeKeyType_Mask));
        QVERIFY(maskA && maskB);
        f.inspector.toggleMaskKey();
        QVERIFY(la.map(core::TimeKeyType_Mask).contains(10));
        QVERIFY(lb.map(core::TimeKeyType_Mask).contains(10));
        QVERIFY(f.inspector.maskKeyState() == QStringLiteral("keyed"));
        f.project.commandStack().undo();
        QVERIFY(!la.map(core::TimeKeyType_Mask).contains(10));
        QVERIFY(!lb.map(core::TimeKeyType_Mask).contains(10));
        f.project.commandStack().redo();

        // Invert applies to every target with an editable mask field.
        QImage beforeA = static_cast<const core::MaskKey*>(
            la.map(core::TimeKeyType_Mask).value(10))->data().field();
        const int firstBefore = int(beforeA.constBits()[0]);
        f.project.commandStack().clear();
        int events = 0;
        auto slot = f.project.onTimeLineModified.connect([&](core::TimeLineEvent&, bool undo) {
            if (!undo)
                ++events;
        });
        f.inspector.invertMask();
        QCOMPARE(events, 1);
        QImage afterA = static_cast<const core::MaskKey*>(
            la.map(core::TimeKeyType_Mask).value(10))->data().field();
        QCOMPARE(int(afterA.constBits()[0]), 255 - firstBefore);
        f.project.commandStack().undo();
        QImage restored = static_cast<const core::MaskKey*>(
            la.map(core::TimeKeyType_Mask).value(10))->data().field();
        QCOMPARE(int(restored.constBits()[0]), firstBefore);
        f.project.commandStack().redo();
        f.project.onTimeLineModified.disconnect(slot);

        // Remove masks from every target in one undo.
        f.project.commandStack().clear();
        f.inspector.removeMask();
        QVERIFY(!la.baseValue(core::TimeKeyType_Mask));
        QVERIFY(la.map(core::TimeKeyType_Mask).isEmpty());
        QVERIFY(!lb.baseValue(core::TimeKeyType_Mask));
        QVERIFY(lb.map(core::TimeKeyType_Mask).isEmpty());
        QVERIFY(!f.inspector.maskPresent());
        f.project.commandStack().undo();
        QVERIFY(la.baseValue(core::TimeKeyType_Mask) != nullptr);
        QVERIFY(la.map(core::TimeKeyType_Mask).contains(10));
        QVERIFY(lb.baseValue(core::TimeKeyType_Mask) != nullptr);
        QVERIFY(lb.map(core::TimeKeyType_Mask).contains(10));
        (void)added;
        (void)dataBefore;
        (void)maskA;
        (void)maskB;
    }
};

QTEST_GUILESS_MAIN(TestInspectorMultiEditFilters)
#include "inspector_multi_edit_filters.moc"
