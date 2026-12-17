// The Inspector's live-preview, cancel and lifecycle contract: one aggregate
// command per scrub gesture, one event per changed sample (none on a no-op),
// commit keeping that command as a single undo entry, Escape/cancel restoring
// the press snapshot and discarding the stack entry, stale-epoch rejection on
// selection/frame/undo, playback/project/tree cancellation, filter state-field
// preview, and a 64-target one-command/one-event latency contract.
//
// harness: Qt Test (QTEST_GUILESS_MAIN: Project + FolderNodes + inspector/filter
// models; no window, no GL).
#include <QCoreApplication>
#include <QTest>
#include <QVector>
#include <memory>

#include "cmnd/BasicCommands.h"
#include "cmnd/ScopedMacro.h"
#include "cmnd/Stack.h"
#include "core/Animator.h"
#include "core/ChannelKey.h"
#include "core/ChannelTrack.h"
#include "core/FolderNode.h"
#include "core/Project.h"
#include "core/PropertyTrack.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"
#include "core/WaveStateKey.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/prop/PropertyLiveSession.h"
#include "gui/ViaPoint.h"
#include "gui/qml/FilterStackModel.h"
#include "gui/qml/InspectorRowModel.h"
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

    Fixture(): project(QStringLiteral("inspector_multi_edit_preview.anie"), animator, nullptr),
               inspector(nullptr) {
        project.attribute().setFrameRange(util::Range(0, 60));
        project.attribute().setFps(24);
        project.attribute().setImageSize(QSize(128, 128));
        animator.setFrame(10);
        inspector.setProject(&project);
    }
    std::unique_ptr<core::FolderNode> folder(const QString& aName, float aX = 0.0f,
                                             float aY = 0.0f) {
        auto node = std::make_unique<core::FolderNode>(aName);
        node->setDefaultPosture(QVector2D(aX, aY));
        return node;
    }
};

float base(const core::TimeLine& aLine, core::TimeKeyType aType, int aComp) {
    return aLine.channelBaseValue(aType, aComp);
}
float keyVal(const core::TimeLine& aLine, core::TimeKeyType aType, int aComp, int aFrame) {
    const core::ChannelKey* key = aLine.channelKey(aType, aComp, aFrame);
    return key ? key->value() : -9999.0f;
}
} // namespace

class TestInspectorMultiEditPreview: public QObject {
    Q_OBJECT

private slots:
    void previewAcrossMixedTargetsOneCommand() {
        Fixture f;
        auto a = f.folder(QStringLiteral("A"), 0.0f, 100.0f);
        auto b = f.folder(QStringLiteral("B"), 1.0f, 200.0f);
        b->timeLine()->channelTrack(core::TimeKeyType_Move, 0)->insertKey(10, 10.0f);
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        f.project.commandStack().clear();

        int events = 0;
        int undos = 0;
        core::TimeLineEvent lastEvent;
        auto slot = f.project.onTimeLineModified.connect([&](core::TimeLineEvent& e, bool undo) {
            lastEvent = e;
            if (undo)
                ++undos;
            else
                ++events;
        });
        f.inspector.move()->beginFieldEdit(0);
        f.inspector.move()->previewValue(0, 12.0);
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 12.0));
        QVERIFY(nearly(keyVal(*b->timeLine(), core::TimeKeyType_Move, 0, 10), 12.0));
        QCOMPARE(events, 1);
        QVERIFY(f.inspector.liveSession().isStarted());
        QVERIFY(f.project.commandStack().isModifiable(f.inspector.liveSession().command()));
        // A value-only preview sample is the session's own event.
        QVERIFY(f.inspector.isOwnLiveEvent(lastEvent));
        f.inspector.move()->previewValue(0, 18.0);
        QCOMPARE(events, 2);
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 18.0));
        QVERIFY(nearly(keyVal(*b->timeLine(), core::TimeKeyType_Move, 0, 10), 18.0));
        f.inspector.move()->commitFieldEdit(0, 18.0);
        QCOMPARE(events, 2);
        QVERIFY(!f.inspector.liveSession().isActive());
        bool undone = false;
        f.project.commandStack().undo(&undone);
        QVERIFY(undone);
        QCOMPARE(undos, 1);
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 0.0));
        QVERIFY(nearly(keyVal(*b->timeLine(), core::TimeKeyType_Move, 0, 10), 10.0));
        QVERIFY(f.project.commandStack().undo() == QString());
        f.project.commandStack().redo();
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 18.0));
        QVERIFY(nearly(keyVal(*b->timeLine(), core::TimeKeyType_Move, 0, 10), 18.0));
        f.project.onTimeLineModified.disconnect(slot);
    }

    void noOpAndSameSampleEmitNothing() {
        Fixture f;
        auto a = f.folder(QStringLiteral("A"), 5.0f, 100.0f);
        auto b = f.folder(QStringLiteral("B"), 5.0f, 200.0f);
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        f.project.commandStack().clear();
        int events = 0;
        auto slot = f.project.onTimeLineModified.connect([&](core::TimeLineEvent&, bool undo) {
            if (!undo)
                ++events;
        });
        f.inspector.move()->beginFieldEdit(0);
        f.inspector.move()->previewValue(0, 5.0); // unchanged
        QCOMPARE(events, 0);
        QVERIFY(f.project.commandStack().lastCommand() == nullptr);
        f.inspector.move()->previewValue(0, 7.0);
        QCOMPARE(events, 1);
        f.inspector.move()->previewValue(0, 7.0); // same sample
        QCOMPARE(events, 1);
        f.inspector.move()->previewValue(0, 9.0);
        QCOMPARE(events, 2);
        f.inspector.move()->commitFieldEdit(0, 9.0); // same as last preview
        QCOMPARE(events, 2);
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 9.0));
        QVERIFY(nearly(base(*b->timeLine(), core::TimeKeyType_Move, 0), 9.0));
        f.project.onTimeLineModified.disconnect(slot);
        bool undone = false;
        f.project.commandStack().undo(&undone);
        QVERIFY(undone);
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 5.0));
        QVERIFY(f.project.commandStack().undo() == QString());
        f.project.commandStack().redo();
        QVERIFY(nearly(base(*b->timeLine(), core::TimeKeyType_Move, 0), 9.0));
    }

    void previewCommitKeepsOneCommand() {
        Fixture f;
        auto a = f.folder(QStringLiteral("A"), 0.0f, 100.0f);
        auto b = f.folder(QStringLiteral("B"), 1.0f, 200.0f);
        b->timeLine()->channelTrack(core::TimeKeyType_Move, 0)->insertKey(10, 10.0f);
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        f.project.commandStack().clear();
        int events = 0;
        auto slot = f.project.onTimeLineModified.connect([&](core::TimeLineEvent&, bool undo) {
            if (!undo)
                ++events;
        });
        f.inspector.move()->beginFieldEdit(0);
        f.inspector.move()->previewValue(0, 12.0);
        f.inspector.move()->previewValue(0, 20.0);
        f.inspector.move()->commitFieldEdit(0, 20.0);
        QCOMPARE(events, 2);
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 20.0));
        QVERIFY(nearly(keyVal(*b->timeLine(), core::TimeKeyType_Move, 0, 10), 20.0));
        QCOMPARE(b->timeLine()->channelTrack(core::TimeKeyType_Move, 0)->keyCount(), 1);
        bool undone = false;
        f.project.commandStack().undo(&undone);
        QVERIFY(undone);
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 0.0));
        QVERIFY(nearly(keyVal(*b->timeLine(), core::TimeKeyType_Move, 0, 10), 10.0));
        QVERIFY(f.project.commandStack().undo() == QString());
        f.project.commandStack().redo();
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 20.0));
        QVERIFY(nearly(keyVal(*b->timeLine(), core::TimeKeyType_Move, 0, 10), 20.0));
        f.project.onTimeLineModified.disconnect(slot);
    }

    void previewWaveShapeAndImageOffset() {
        Fixture f;
        auto a = f.folder(QStringLiteral("A"), 0.0f, 0.0f);
        auto b = f.folder(QStringLiteral("B"), 0.0f, 0.0f);
        ctrl::TimeLineUtil::addFilter(f.project, *a, core::TimeKeyType_Wave);
        ctrl::TimeLineUtil::addFilter(f.project, *b, core::TimeKeyType_Wave);
        f.project.commandStack().clear();
        auto* pa = a->timeLine()->property(core::TimeKeyType_Wave);
        auto* pb = b->timeLine()->property(core::TimeKeyType_Wave);
        auto sa = std::make_unique<core::WaveStateKey>();
        sa->setSpeed(0.4f);
        sa->setCrest(2.0f);
        pa->state().setBaseState(std::move(sa));
        auto sb = std::make_unique<core::WaveStateKey>();
        sb->setSpeed(0.4f);
        sb->setCrest(3.0f);
        pb->state().setBaseState(std::move(sb));
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        gui::FilterRowModel* wave = nullptr;
        for (int i = 0; i < f.inspector.filters()->rows().size(); ++i) {
            if (f.inspector.filters()->rowAt(i)->kind() == QStringLiteral("wave"))
                wave = f.inspector.filters()->rowAt(i);
        }
        QVERIFY(wave);
        int events = 0;
        auto slot = f.project.onTimeLineModified.connect([&](core::TimeLineEvent&, bool undo) {
            if (!undo)
                ++events;
        });
        wave->beginFieldEdit(wave->waveSpeedField());
        wave->previewValue(wave->waveSpeedField(), 3.0);
        QVERIFY(nearly(static_cast<const core::WaveStateKey*>(pa->state().baseState())->speed(), 3.0));
        QVERIFY(nearly(static_cast<const core::WaveStateKey*>(pb->state().baseState())->speed(), 3.0));
        QVERIFY(nearly(static_cast<const core::WaveStateKey*>(pa->state().baseState())->crest(), 2.0));
        QVERIFY(nearly(static_cast<const core::WaveStateKey*>(pb->state().baseState())->crest(), 3.0));
        QCOMPARE(events, 1);
        wave->previewValue(wave->waveSpeedField(), 5.0);
        QCOMPARE(events, 2);
        wave->commitFieldEdit(wave->waveSpeedField(), 5.0);
        QCOMPARE(events, 2);
        f.project.commandStack().undo();
        QVERIFY(nearly(static_cast<const core::WaveStateKey*>(pa->state().baseState())->speed(), 0.4));
        QVERIFY(nearly(static_cast<const core::WaveStateKey*>(pb->state().baseState())->speed(), 0.4));
        f.project.commandStack().redo();
        QVERIFY(nearly(static_cast<const core::WaveStateKey*>(pa->state().baseState())->speed(), 5.0));
        QVERIFY(nearly(static_cast<const core::WaveStateKey*>(pb->state().baseState())->speed(), 5.0));
        f.project.onTimeLineModified.disconnect(slot);

        // Image offset previews both the property channels and preserves the
        // sibling component (single-target legacy channel store).
        f.project.commandStack().clear();
        f.inspector.setSelection(nullptr, {a.get()});
        f.inspector.refresh();
        a->timeLine()->setChannelBaseValue(core::TimeKeyType_Image, 1, -7.0f);
        f.inspector.image()->previewValue(0, 12.0); // center -> offset -12
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Image, 0), -12.0));
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Image, 1), -7.0));
        f.inspector.image()->setCenterX(12.0);
        bool undone = false;
        f.project.commandStack().undo(&undone);
        QVERIFY(undone);
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Image, 0), 0.0));
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Image, 1), -7.0));
        QVERIFY(f.project.commandStack().undo() == QString());
        f.project.commandStack().redo();
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Image, 0), -12.0));
    }

    void cancelRestoresAndLeavesNoHistory() {
        Fixture f;
        auto a = f.folder(QStringLiteral("A"), 1.0f, 100.0f);
        auto b = f.folder(QStringLiteral("B"), 2.0f, 200.0f);
        f.inspector.accessor().setAutoKey(true);
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        f.project.commandStack().clear();
        int pushes = 0;
        int restores = 0;
        auto slot = f.project.onTimeLineModified.connect([&](core::TimeLineEvent& e, bool undo) {
            if (undo)
                ++restores;
            else if (e.type() == core::TimeLineEvent::Type_PushKey)
                ++pushes;
        });
        f.inspector.move()->beginFieldEdit(0);
        f.inspector.move()->previewValue(0, 15.0);
        QVERIFY(a->timeLine()->hasChannelKey(core::TimeKeyType_Move, 0, 10));
        QVERIFY(b->timeLine()->hasChannelKey(core::TimeKeyType_Move, 0, 10));
        QCOMPARE(pushes, 1);
        f.inspector.move()->previewValue(0, 25.0);
        f.inspector.move()->cancelFieldEdit(0);
        QVERIFY(!a->timeLine()->hasChannelKey(core::TimeKeyType_Move, 0, 10));
        QVERIFY(!b->timeLine()->hasChannelKey(core::TimeKeyType_Move, 0, 10));
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 1.0));
        QVERIFY(nearly(base(*b->timeLine(), core::TimeKeyType_Move, 0), 2.0));
        QCOMPARE(restores, 1);
        QVERIFY(f.project.commandStack().lastCommand() == nullptr);
        f.inspector.refresh();
        QVERIFY(f.inspector.move()->xMixed());
        f.project.onTimeLineModified.disconnect(slot);
        f.inspector.accessor().setAutoKey(false);
    }

    void stackDiscardLastEditLevel() {
        TestAnimator animator;
        core::Project project(QStringLiteral("discard.anie"), animator, nullptr);
        cmnd::Stack& stack = project.commandStack();
        int value = 0;
        {
            cmnd::ScopedMacro macro(stack, QStringLiteral("gesture"));
            stack.push(new cmnd::Delegatable(
                [&]() { value = 5; }, [&]() { value = 0; }
            ));
        }
        QCOMPARE(value, 5);
        QVERIFY(stack.lastCommand() != nullptr);
        const cmnd::Base* top = stack.lastCommand();
        QVERIFY(stack.isEdited());
        QVERIFY(stack.discardLastEdit(top));
        QCOMPARE(value, 0);
        QVERIFY(!stack.isEdited());
        QVERIFY(stack.lastCommand() == nullptr);
        QVERIFY(!stack.discardLastEdit(top));
    }

    void selectionFrameAndUndoInvalidateGesture() {
        Fixture f;
        auto a = f.folder(QStringLiteral("A"), 0.0f, 0.0f);
        auto b = f.folder(QStringLiteral("B"), 1.0f, 0.0f);
        b->timeLine()->channelTrack(core::TimeKeyType_Move, 0)->insertKey(10, 10.0f);
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        f.project.commandStack().clear();

        // Selection change commits the last preview and rejects stale callbacks.
        f.inspector.move()->beginFieldEdit(0);
        f.inspector.move()->previewValue(0, 7.0);
        f.inspector.setSelection(nullptr, {a.get()});
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 7.0));
        QVERIFY(nearly(keyVal(*b->timeLine(), core::TimeKeyType_Move, 0, 10), 7.0));
        QVERIFY(f.project.commandStack().lastCommand() != nullptr);
        f.inspector.move()->previewValue(0, 99.0);
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 7.0));
        QVERIFY(nearly(keyVal(*b->timeLine(), core::TimeKeyType_Move, 0, 10), 7.0));
        f.project.commandStack().undo();
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 0.0));
        QVERIFY(nearly(keyVal(*b->timeLine(), core::TimeKeyType_Move, 0, 10), 10.0));

        // Frame change ends the gesture at its pinned frame; stale samples reject.
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        f.inspector.move()->beginFieldEdit(0);
        f.inspector.move()->previewValue(0, 8.0);
        f.animator.setFrame(20);
        f.inspector.refreshFrame();
        QVERIFY(!b->timeLine()->hasChannelKey(core::TimeKeyType_Move, 0, 20));
        QVERIFY(nearly(keyVal(*b->timeLine(), core::TimeKeyType_Move, 0, 10), 8.0));
        f.inspector.move()->previewValue(0, 55.0);
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 8.0));
        QVERIFY(!b->timeLine()->hasChannelKey(core::TimeKeyType_Move, 0, 20));

        // Undo mid-scrub aborts and rejects stale samples until a fresh gesture.
        f.animator.setFrame(10);
        f.inspector.refreshFrame();
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        f.project.commandStack().clear();
        f.inspector.move()->beginFieldEdit(0);
        f.inspector.move()->previewValue(0, 11.0);
        const cmnd::Base* premature = f.project.commandStack().lastCommand();
        QVERIFY(premature != nullptr);
        f.project.commandStack().undo();
        f.inspector.refreshKeys();
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 8.0));
        f.inspector.move()->previewValue(0, 12.0);
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 8.0));
        // Rejected: no fresh command replaced the undone redo entry.
        QVERIFY(f.project.commandStack().lastCommand() == premature);
        // A fresh explicit gesture may start again.
        f.inspector.move()->beginFieldEdit(0);
        f.inspector.move()->previewValue(0, 13.0);
        QCOMPARE(f.inspector.move()->x(), 13.0);
        f.inspector.move()->cancelFieldEdit(0);
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 8.0));
    }

    void playbackProjectAndTreeCancel() {
        Fixture f;
        auto a = f.folder(QStringLiteral("A"), 0.0f, 0.0f);
        auto b = f.folder(QStringLiteral("B"), 0.0f, 0.0f);
        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        f.project.commandStack().clear();
        f.inspector.move()->previewValue(0, 4.0);
        QVERIFY(!f.inspector.playbackActive());
        f.inspector.setPlaybackActive(true);
        QVERIFY(f.inspector.playbackActive());
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 0.0));
        QVERIFY(f.project.commandStack().lastCommand() == nullptr);
        // Preview while playing is rejected.
        f.inspector.move()->previewValue(0, 4.0);
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 0.0));
        f.inspector.setPlaybackActive(false);

        f.inspector.move()->beginFieldEdit(0);
        f.inspector.move()->previewValue(0, 6.0);
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 6.0));
        f.inspector.onTreeRestructured();
        QCOMPARE(f.inspector.targetCount(), 0);
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 0.0));

        f.inspector.setSelection(nullptr, {a.get(), b.get()});
        f.inspector.refresh();
        f.inspector.move()->beginFieldEdit(0);
        f.inspector.move()->previewValue(0, 6.0);
        TestAnimator anim2;
        core::Project project2(QStringLiteral("other.anie"), anim2, nullptr);
        f.inspector.setProject(&project2);
        QCOMPARE(f.inspector.targetCount(), 0);
        QVERIFY(nearly(base(*a->timeLine(), core::TimeKeyType_Move, 0), 0.0));
    }

    void sixtyFourTargetsOneEventOneUndo() {
        Fixture f;
        std::vector<std::unique_ptr<core::FolderNode>> nodes;
        QVector<core::ObjectNode*> targets;
        for (int i = 0; i < 64; ++i) {
            auto node = f.folder(QStringLiteral("N%1").arg(i), float(i), 0.0f);
            node->setDefaultOpacity(1.0f);
            targets.append(node.get());
            nodes.push_back(std::move(node));
        }
        f.inspector.setSelection(nullptr, targets);
        f.inspector.refresh();
        QCOMPARE(f.inspector.targetCount(), 64);
        f.project.commandStack().clear();
        int events = 0;
        auto slot = f.project.onTimeLineModified.connect([&](core::TimeLineEvent&, bool undo) {
            if (!undo)
                ++events;
        });
        f.inspector.opacity()->setOpacity(0.5);
        QCOMPARE(events, 1);
        for (const auto& node : nodes)
            QVERIFY(nearly(base(*node->timeLine(), core::TimeKeyType_Opacity, 0), 0.5));
        bool undone = false;
        f.project.commandStack().undo(&undone);
        QVERIFY(undone);
        for (const auto& node : nodes)
            QVERIFY(nearly(base(*node->timeLine(), core::TimeKeyType_Opacity, 0), 1.0));
        QVERIFY(f.project.commandStack().undo() == QString());
        f.project.onTimeLineModified.disconnect(slot);
    }
};

QTEST_GUILESS_MAIN(TestInspectorMultiEditPreview)
#include "inspector_multi_edit_preview.moc"
