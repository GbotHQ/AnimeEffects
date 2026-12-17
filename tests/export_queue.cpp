// The queue's bookkeeping, without a GL context: enqueue, one at a time,
// finish in order, a result per item, retry, remove.
// harness: Qt Test GUILESS (a QCoreApplication and the queue/view models: no
// widget, no GL, so the widget rung would be escalation).
//
// The WORKER path is gated where a real viewport exists
// (media_exporter_e2e's §14); this test is the part that must hold on every
// machine, including one with no GL at all: with no share context the queue
// runs the same job inline, and its item lifecycle is still exactly one
// itemFinished per item and an idle queue afterwards.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/export_queue
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTest>
#include <QTemporaryDir>
#include <QTextStream>

#include <functional>
#include <vector>

#include "XCAssert.h"
#include "core/Animator.h"
#include "core/FolderNode.h"
#include "core/ObjectTree.h"
#include "core/Project.h"
#include "core/TimeLine.h"
#include "core/FFDKey.h"
#include "core/ChannelTrack.h"
#include "ctrl/export/ExportJob.h"
#include "gui/AudioPlaybackWidget.h"
#include "gui/export/ExportFormModel.h"
#include "gui/export/ExportHistoryModel.h"
#include "gui/export/ExportJobController.h"
#include "gui/export/ExportQueue.h"
#include "gui/export/ExportQueueModel.h"

// The core library references the application's globals and one GUI-side audio
// loader stub (core/Project.cpp's .aemus sidecar path), even though this gate
// never loads a project.
XCAssertHandler* gXCAssertHandler = nullptr;
XCErrorHandler* gXCErrorHandler = nullptr;

using namespace ctrl::exporting;

namespace {
[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

// Non-fatal, like the old counter: a failed check still reports the rest.
#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

// The state being asserted, with a timeout - never a fixed sleep.
bool spinUntil(const std::function<bool()>& aDone, int aTimeoutMs = 5000) {
    QElapsedTimer timer;
    timer.start();
    while (!aDone() && timer.elapsed() < aTimeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return aDone();
}

// A start the queue withholds is a QUEUED invocation on the queue object, so
// delivering a marker queued after it proves the queue had its turn. This is the
// predicate form of "give it a moment": one event-loop round trip, and a marker
// the loop really delivered.
bool oneQueuedRoundTrip() {
    QObject marker;
    bool delivered = false;
    QMetaObject::invokeMethod(&marker, [&delivered] { delivered = true; }, Qt::QueuedConnection);
    return spinUntil([&delivered] { return delivered; }, 2000);
}

bool itemFinished(const gui::ExportQueue& aQueue, int aIndex) {
    const gui::ExportQueue::Item* item = aQueue.itemAt(aIndex);
    return item && item->finished;
}

// The spec every case uses: a job with NO project fails in the planner, before a
// renderer exists - the cheapest deterministic failure, and exactly the queue's
// concern here. The output path is still this run's own: a fixed one is the name
// a concurrent run would also write if the planner's refusal ever moved.
ExportSpec makeSpec(const QTemporaryDir& aDir) {
    ExportSpec spec;
    spec.output.path = aDir.filePath(QStringLiteral("never-written.mp4"));
    spec.output.overwrite = OverwritePolicy::KeepBoth;
    return spec;
}

class NullAnimator : public core::Animator {
public:
    core::Frame currentFrame() const override { return core::Frame(); }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
};

// A real (minimal) document so enqueue can capture a life-linked source; the
// injected executor keeps this a GL-free bookkeeping gate and receives the
// frozen in-memory clone, never the live project.
class TestQueue : public gui::ExportQueue {
public:
    TestQueue() {
        mRoot = new core::FolderNode(QStringLiteral("root"));
        mProject.objectTree().grabTopNode(mRoot);
        setJobExecutor([](const core::Project&, const ExportSpec&,
                          const QVector<media::AudioMixer::Track>&) {
            ExportResult result;
            result.status = ExportStatus::Failed;
            result.error = ExportError{ExportError::InvalidSpec,
                                       QStringLiteral("The export was refused in planning."),
                                       QString()};
            return result;
        });
    }
    ~TestQueue() override {
        shutdown();
    }
    int enqueueJob(const ExportSpec& aSpec, const QVector<media::AudioMixer::Track>& aTracks,
                   const QString& aLabel, const QString& aDestination = QString()) {
        return enqueue(&mProject, aSpec, aTracks, aLabel, aDestination);
    }
    core::Project& project() { return mProject; }
    core::FolderNode* root() { return mRoot; }
private:
    NullAnimator mAnimator;
    core::Project mProject{QString(), mAnimator, nullptr};
    core::FolderNode* mRoot = nullptr;
};

// Two enqueued jobs that both finish, for the cases that read a concluded queue.
void runTwoJobs(TestQueue& aQueue, const ExportSpec& aSpec) {
    aQueue.enqueueJob(aSpec, {}, QStringLiteral("first.mp4"), QStringLiteral("Video"));
    aQueue.enqueueJob(aSpec, {}, QStringLiteral("second.mp4"), QStringLiteral("Video"));
    spinUntil([&aQueue] { return itemFinished(aQueue, 0) && itemFinished(aQueue, 1); });
}
} // namespace

class TestExportQueue : public QObject {
    Q_OBJECT

private slots:
    void aNewQueueIsEmptyAndIdle() {
        TestQueue queue;
        check(!queue.usedWorker(), QStringLiteral("no share context means the inline path"));
        check(queue.count() == 0 && !queue.running(), QStringLiteral("a new queue is empty and idle"));
    }

    void enqueueReturnsTheIndexAndKeepsTheLabel() {
        QTemporaryDir outputDir;
        check(outputDir.isValid(), QStringLiteral("a scratch directory for the job's output path"));
        const ExportSpec spec = makeSpec(outputDir);
        TestQueue queue;
        const int first = queue.enqueueJob(spec, {}, QStringLiteral("first.mp4"),
                                        QStringLiteral("Video"));
        const int second = queue.enqueueJob(spec, {}, QStringLiteral("second.mp4"),
                                         QStringLiteral("Video"));
        check(first == 0 && second == 1 && queue.count() == 2,
              QStringLiteral("enqueue returns the item's index"));
        check(queue.itemAt(0) && queue.itemAt(0)->label == QStringLiteral("first.mp4"),
              QStringLiteral("the item keeps the caller's label"));
        // Leave nothing pending for the queue's own destructor to race.
        spinUntil([&queue] { return itemFinished(queue, 0) && itemFinished(queue, 1); });
    }

    void bothItemsFinishOnceInOrderAndFeedTheHistory() {
        QTemporaryDir outputDir;
        QVERIFY(outputDir.isValid());
        const ExportSpec spec = makeSpec(outputDir);
        TestQueue queue;
        std::vector<int> finished;
        QObject::connect(&queue, &gui::ExportQueue::itemFinished,
                         [&finished](int aIndex) { finished.push_back(aIndex); });

        // The history hook: the queue reports EVERY concluded item, which is what
        // makes a job added straight to the queue reach the Exports panel.
        struct HookRecord { QString label; QString destination; ExportStatus status; };
        QVector<HookRecord> hookRecords;
        queue.setResultHook([&hookRecords](const gui::ExportQueue::Item& aItem) {
            hookRecords.append({aItem.label, aItem.destinationLabel, aItem.result.status});
        });

        runTwoJobs(queue, spec);
        check(spinUntil([&queue] { return itemFinished(queue, 0) && itemFinished(queue, 1); }),
              QStringLiteral("both items finish"));
        check(finished.size() == 2 && finished[0] == 0 && finished[1] == 1,
              QStringLiteral("each item finishes once, in order"));
        check(hookRecords.size() == 2,
              QStringLiteral("the result hook saw both finished items (the history's feed)"));
        check(!hookRecords.isEmpty() && hookRecords.first().destination
                  == QStringLiteral("Video")
                  && hookRecords.first().status == ExportStatus::Failed,
              QStringLiteral("with the destination label and the real status"));
        check(!queue.running() && queue.runningIndex() == -1,
              QStringLiteral("the queue is idle afterwards"));
        check(queue.runningLabel().isEmpty() && queue.runningProgress() < 0.0,
              QStringLiteral("and the live label/progress are cleared"));
    }

    void oneHistoryRecordPerConcludedQueueItem() {
        QTemporaryDir outputDir;
        QVERIFY(outputDir.isValid());

        gui::ExportHistoryModel history;
        history.setStoragePath(outputDir.filePath(QStringLiteral("history.json")));
        TestQueue queue;
        // The application's one history feed: the queue's result hook sees EVERY
        // concluded item, including the dialog's own item.
        queue.setResultHook([&history](const gui::ExportQueue::Item& aItem) {
            history.addResult(aItem.result, aItem.spec, aItem.destinationLabel);
        });

        gui::ExportFormModel::Init init;
        init.nativeSize = QSize(32, 32);
        init.nativeFps = 24;
        init.projectFirstFrame = 0;
        init.projectLastFrame = 0;
        init.playhead = 0;
        init.ranges = {ctrl::FrameRange{0, 0}};
        init.projectName = QStringLiteral("queued.anie");
        init.outputDirectory = outputDir.path();
        init.outputName = QStringLiteral("queued");
        init.destinationId = QStringLiteral("generic.video");
        gui::ExportFormModel form(init);
        gui::ExportJobController controller(&form, &queue, &history);
        controller.setProject(&queue.project());

        controller.start();
        check(spinUntil([&controller] { return controller.hasResult(); }),
              QStringLiteral("the controller's queued item concluded"));
        check(history.count() == 1,
              QStringLiteral("one concluded queue item writes ONE history record (%1)")
                  .arg(history.count()));

        // A job enqueued directly is still recorded by the hook, once.
        const int second = queue.enqueueJob(form.buildSpec(), {},
                                         QStringLiteral("second.mp4"),
                                         QStringLiteral("Video"));
        check(spinUntil([&queue, second] {
                  const gui::ExportQueue::Item* item = queue.itemAt(second);
                  return item && item->finished;
              }),
              QStringLiteral("the directly queued item concluded"));
        check(history.count() == 2,
              QStringLiteral("one history record per concluded item, hook included (%1)")
                  .arg(history.count()));
    }

    void canceledPendingWritesOneHistoryRecord() {
        QTemporaryDir outputDir;
        QVERIFY(outputDir.isValid());

        gui::ExportHistoryModel history;
        history.setStoragePath(outputDir.filePath(QStringLiteral("history.json")));
        TestQueue queue;
        queue.setPaused(true);
        // The application's one history feed; this item is removed before it
        // ever reaches the queue's conclusion, so the hook must not see it and
        // the controller must record the canceled result exactly once.
        queue.setResultHook([&history](const gui::ExportQueue::Item& aItem) {
            history.addResult(aItem.result, aItem.spec, aItem.destinationLabel);
        });

        gui::ExportFormModel::Init init;
        init.nativeSize = QSize(32, 32);
        init.nativeFps = 24;
        init.projectFirstFrame = 0;
        init.projectLastFrame = 0;
        init.playhead = 0;
        init.ranges = {ctrl::FrameRange{0, 0}};
        init.projectName = QStringLiteral("pending.anie");
        init.outputDirectory = outputDir.path();
        init.outputName = QStringLiteral("pending");
        init.destinationId = QStringLiteral("generic.video");
        gui::ExportFormModel form(init);
        gui::ExportJobController controller(&form, &queue, &history);
        controller.setProject(&queue.project());

        controller.start();
        check(controller.running(), QStringLiteral("the controller owns its awaited item"));
        check(queue.count() == 1 && !queue.running(),
              QStringLiteral("the paused queue holds the item as waiting"));
        controller.cancel();
        check(!controller.running() && controller.hasResult(),
              QStringLiteral("canceling the waiting item concludes the controller"));
        check(controller.resultStatus() == QStringLiteral("canceled"),
              QStringLiteral("with the Canceled status (%1)").arg(controller.resultStatus()));
        check(queue.count() == 0, QStringLiteral("the waiting row is removed from the queue"));
        check(history.count() == 1,
              QStringLiteral("one history record for the canceled pending item (%1)")
                  .arg(history.count()));
        if (history.count() >= 1) {
            const QModelIndex row = history.index(0, 0);
            check(history.data(row, gui::ExportHistoryModel::StatusRole).toString()
                      == QStringLiteral("canceled"),
                  QStringLiteral("the record is canceled"));
            check(history.data(row, gui::ExportHistoryModel::PathRole).toString()
                      == controller.spec().output.path,
                  QStringLiteral("and names the path it would have written"));
        }
    }

    void aFailedItemCarriesThePlannersCode() {
        QTemporaryDir outputDir;
        QVERIFY(outputDir.isValid());
        const ExportSpec spec = makeSpec(outputDir);
        TestQueue queue;
        runTwoJobs(queue, spec);
        QVERIFY(spinUntil([&queue] { return itemFinished(queue, 0) && itemFinished(queue, 1); }));
        for (int i = 0; i < 2; ++i) {
            const gui::ExportQueue::Item* item = queue.itemAt(i);
            check(item && item->result.status == ExportStatus::Failed,
                  QStringLiteral("item %1 holds a Failed result").arg(i));
            check(item && item->result.error.code == ExportError::InvalidSpec,
                  QStringLiteral("item %1 carries the planner's code, not a queue fallback").arg(i));
        }
    }

    void theModelShowsOneRowPerJob() {
        QTemporaryDir outputDir;
        QVERIFY(outputDir.isValid());
        const ExportSpec spec = makeSpec(outputDir);
        TestQueue queue;
        gui::ExportQueueModel model(&queue);
        runTwoJobs(queue, spec);
        QVERIFY(spinUntil([&queue] { return itemFinished(queue, 0) && itemFinished(queue, 1); }));

        check(model.rowCount() == 2, QStringLiteral("the model shows one row per job"));
        const QModelIndex row0 = model.index(0, 0);
        const QModelIndex row1 = model.index(1, 0);
        check(model.data(row0, gui::ExportQueueModel::LabelRole).toString()
                  == QStringLiteral("first.mp4"),
              QStringLiteral("the row carries the file's label"));
        check(model.data(row0, gui::ExportQueueModel::StatusRole).toString()
                  == QStringLiteral("failed"),
              QStringLiteral("a failed job says so (%1)")
                  .arg(model.data(row0, gui::ExportQueueModel::StatusRole).toString()));
        check(model.data(row0, gui::ExportQueueModel::CanRetryRole).toBool()
                  && model.data(row0, gui::ExportQueueModel::CanRemoveRole).toBool()
                  && !model.data(row0, gui::ExportQueueModel::CanCancelRole).toBool(),
              QStringLiteral("a finished row offers Retry and Remove, and no Cancel"));
        check(!model.data(row0, gui::ExportQueueModel::CanRevealRole).toBool(),
              QStringLiteral("a job that wrote no file has no output to reveal"));
        check(model.data(row1, gui::ExportQueueModel::StatusRole).toString()
                  == QStringLiteral("failed"),
              QStringLiteral("the second row has its own state"));
        check(model.summary().contains(QStringLiteral("2 failed")),
              QStringLiteral("the summary says the two jobs FAILED, not 'finished' (%1)")
                  .arg(model.summary()));
    }

    void aRetryReRunsTheSameRow() {
        QTemporaryDir outputDir;
        QVERIFY(outputDir.isValid());
        const ExportSpec spec = makeSpec(outputDir);
        TestQueue queue;
        gui::ExportQueueModel model(&queue);
        std::vector<int> finished;
        QObject::connect(&queue, &gui::ExportQueue::itemFinished,
                         [&finished](int aIndex) { finished.push_back(aIndex); });
        runTwoJobs(queue, spec);
        QVERIFY(spinUntil([&queue] { return itemFinished(queue, 0) && itemFinished(queue, 1); }));
        finished.clear();

        // A retry re-runs the SAME row: one row per job, not a failed row beside a
        // duplicate. Its position is kept, so it runs in the order it is shown.
        queue.retryAt(0);
        check(queue.count() == 2, QStringLiteral("a retry does not append a duplicate row"));
        check(spinUntil([&queue]() { return itemFinished(queue, 0); }),
              QStringLiteral("the retried row runs again"));
        check(finished.size() == 1 && finished[0] == 0,
              QStringLiteral("and reports its own index"));
        check(queue.itemAt(0) && queue.itemAt(0)->finished,
              QStringLiteral("the row is finished again"));
        check(model.rowCount() == 2, QStringLiteral("and the model still shows one row per job"));
    }

    void clearPendingDropsTheWaitingRows() {
        QTemporaryDir outputDir;
        QVERIFY(outputDir.isValid());
        const ExportSpec spec = makeSpec(outputDir);
        TestQueue queue;
        gui::ExportQueueModel model(&queue);
        runTwoJobs(queue, spec);
        QVERIFY(spinUntil([&queue] { return itemFinished(queue, 0) && itemFinished(queue, 1); }));

        // Pending items cannot outlive the window that queued them: clearPending()
        // removes them and leaves the finished records.
        queue.retryAt(0); // pending again
        check(queue.count() == 2 && !queue.itemAt(0)->finished,
              QStringLiteral("a retried row is pending until it runs"));
        // (The pending row may already have started, so its action set is either
        // Cancel or Remove; what must hold is that Retry is gone.)
        {
            const QVariant canRetry =
                model.data(model.index(0, 0), gui::ExportQueueModel::CanRetryRole);
            check(!canRetry.toBool(), QStringLiteral("a waiting/running row offers no Retry"));
        }
        queue.clearPending();
        check(queue.count() == 1, QStringLiteral("clearPending drops the waiting row (%1 left)")
                                      .arg(queue.count()));
        queue.removeAt(0);
        check(queue.count() == 0, QStringLiteral("a finished item can be forgotten"));
    }

    void clearFinishedDropsTheFinishedRows() {
        QTemporaryDir outputDir;
        QVERIFY(outputDir.isValid());
        const ExportSpec spec = makeSpec(outputDir);
        TestQueue queue;
        // A NEW window starts a NEW queue session: its opener drops the finished
        // rows (the record lives in the Exports dock's history).
        queue.enqueueJob(spec, {}, QStringLiteral("session.mp4"));
        check(spinUntil([&queue] { return itemFinished(queue, 0); }),
              QStringLiteral("one more job finishes"));
        check(queue.count() == 1, QStringLiteral("and leaves a finished row"));
        queue.clearFinished();
        check(queue.count() == 0, QStringLiteral("clearFinished drops the finished row"));
        queue.removeAt(0);
        queue.removeAt(0);
        check(queue.count() == 0, QStringLiteral("removing past the end is a no-op"));
    }

    void aPausedQueueStartsNothingUntilResumed() {
        QTemporaryDir outputDir;
        QVERIFY(outputDir.isValid());
        const ExportSpec spec = makeSpec(outputDir);
        TestQueue held;
        held.setPaused(true);
        check(held.paused(), QStringLiteral("a queue can be paused"));
        held.enqueueJob(spec, {}, QStringLiteral("held.mp4"));
        // The withheld start is a QUEUED invocation: one delivered round trip after
        // it proves the queue had its turn and started nothing. (A fixed sleep was
        // the old form of this and could only ever be a guess.)
        QVERIFY2(oneQueuedRoundTrip(), "the event loop delivered a queued marker");
        check(!held.running() && !itemFinished(held, 0),
              QStringLiteral("a paused queue starts nothing"));
        bool heldFinished = false;
        QObject::connect(&held, &gui::ExportQueue::itemFinished, &held,
                         [&heldFinished](int) { heldFinished = true; });
        held.setPaused(false);
        check(spinUntil([&heldFinished] { return heldFinished; }),
              QStringLiteral("resuming starts the held job"));
    }

    void aWaitingJobMovesAndRunsInTheMovedOrder() {
        QTemporaryDir outputDir;
        QVERIFY(outputDir.isValid());
        const ExportSpec spec = makeSpec(outputDir);
        TestQueue ordered;
        ordered.setPaused(true);
        ordered.enqueueJob(spec, {}, QStringLiteral("one.mp4"));
        ordered.enqueueJob(spec, {}, QStringLiteral("two.mp4"));
        ordered.moveUp(1);
        check(ordered.itemAt(0) && ordered.itemAt(0)->label == QStringLiteral("two.mp4")
                  && ordered.itemAt(1) && ordered.itemAt(1)->label == QStringLiteral("one.mp4"),
              QStringLiteral("moveUp puts the second waiting job first"));
        QStringList runOrder;
        QObject::connect(&ordered, &gui::ExportQueue::itemFinished, &ordered,
                         [&ordered, &runOrder](int aIndex) {
                             const gui::ExportQueue::Item* item = ordered.itemAt(aIndex);
                             runOrder << (item ? item->label : QString());
                         });
        ordered.setPaused(false);
        check(spinUntil([&ordered]() { return ordered.count() == 2 && itemFinished(ordered, 0)
                                              && itemFinished(ordered, 1); }),
              QStringLiteral("both reordered jobs run"));
        check(runOrder == (QStringList{QStringLiteral("two.mp4"), QStringLiteral("one.mp4")}),
              QStringLiteral("in the moved order (%1)")
                  .arg(runOrder.join(QStringLiteral(", "))));
    }

    void theModelExposesTheMoveRoles() {
        QTemporaryDir outputDir;
        QVERIFY(outputDir.isValid());
        const ExportSpec spec = makeSpec(outputDir);
        // The model's move roles and paused proxy, on a held queue: the page's
        // buttons are driven by exactly these.
        TestQueue held;
        held.setPaused(true);
        held.enqueueJob(spec, {}, QStringLiteral("first.mp4"));
        held.enqueueJob(spec, {}, QStringLiteral("second.mp4"));
        gui::ExportQueueModel heldModel(&held);
        check(heldModel.rowCount() == 2, QStringLiteral("the held model has two rows"));
        check(heldModel.paused(), QStringLiteral("and reports the paused queue"));
        const auto role = [&heldModel](int aRow, int aRole) {
            return heldModel.data(heldModel.index(aRow, 0), aRole);
        };
        check(!role(0, gui::ExportQueueModel::CanMoveUpRole).toBool()
                  && role(0, gui::ExportQueueModel::CanMoveDownRole).toBool(),
              QStringLiteral("the first waiting row can move down only"));
        check(role(1, gui::ExportQueueModel::CanMoveUpRole).toBool()
                  && !role(1, gui::ExportQueueModel::CanMoveDownRole).toBool(),
              QStringLiteral("the last can move up only"));
        heldModel.moveUpAt(1);
        check(role(0, gui::ExportQueueModel::LabelRole).toString()
                  == QStringLiteral("second.mp4"),
              QStringLiteral("the model's move action reorders the rows"));
        heldModel.moveDownAt(0);
        check(role(0, gui::ExportQueueModel::LabelRole).toString()
                  == QStringLiteral("first.mp4"),
              QStringLiteral("and the other direction restores it"));
    }

    void theDragMoveCarriesARowAndRefusesBadRanges() {
        QTemporaryDir outputDir;
        QVERIFY(outputDir.isValid());
        const ExportSpec spec = makeSpec(outputDir);
        // The drag path: one move for a whole drag, not N swaps. A range that is
        // not entirely waiting rows is refused (the grip is only drawn on waiting
        // rows, but a drag can still land elsewhere).
        TestQueue dragged;
        dragged.setPaused(true);
        dragged.enqueueJob(spec, {}, QStringLiteral("A.mp4"));
        dragged.enqueueJob(spec, {}, QStringLiteral("B.mp4"));
        dragged.enqueueJob(spec, {}, QStringLiteral("C.mp4"));
        dragged.enqueueJob(spec, {}, QStringLiteral("D.mp4"));
        const auto order = [&dragged]() {
            QStringList out;
            for (int i = 0; i < dragged.count(); ++i)
                out << (dragged.itemAt(i) ? dragged.itemAt(i)->label : QString());
            return out;
        };
        dragged.moveTo(0, 2);
        check(order() == (QStringList{QStringLiteral("B.mp4"), QStringLiteral("C.mp4"), QStringLiteral("A.mp4"), QStringLiteral("D.mp4")}),
              QStringLiteral("moveTo carries a row down past two others (%1)")
                  .arg(order().join(QStringLiteral(", "))));
        dragged.moveTo(3, 1);
        check(order() == (QStringList{QStringLiteral("B.mp4"), QStringLiteral("D.mp4"), QStringLiteral("C.mp4"), QStringLiteral("A.mp4")}),
              QStringLiteral("and up past two others (%1)")
                  .arg(order().join(QStringLiteral(", "))));
        dragged.moveTo(1, 1);
        check(order() == (QStringList{QStringLiteral("B.mp4"), QStringLiteral("D.mp4"), QStringLiteral("C.mp4"), QStringLiteral("A.mp4")}),
              QStringLiteral("moving onto itself changes nothing"));
        dragged.moveTo(-1, 2);
        dragged.moveTo(0, 9);
        check(order() == (QStringList{QStringLiteral("B.mp4"), QStringLiteral("D.mp4"), QStringLiteral("C.mp4"), QStringLiteral("A.mp4")}),
              QStringLiteral("an out-of-range move is refused"));
        gui::ExportQueueModel dragModel(&dragged);
        dragModel.moveTo(0, 3);
        check(order() == (QStringList{QStringLiteral("D.mp4"), QStringLiteral("C.mp4"), QStringLiteral("A.mp4"), QStringLiteral("B.mp4")}),
              QStringLiteral("the model delegates the drag move (%1)")
                  .arg(order().join(QStringLiteral(", "))));
    }

    void enqueueFailureLeavesNoRowAndNoProjectPointer() {
        TestQueue queue;
        QString error;
        const ExportSpec spec = makeSpec(QTemporaryDir());
        const int index = queue.enqueue(nullptr, spec, {}, QStringLiteral("bad.mp4"),
                                        QStringLiteral("Video"), &error);
        check(index < 0 && !error.isEmpty(),
              QStringLiteral("enqueue without a document fails with a stated error"));
        check(queue.count() == 0, QStringLiteral("a failed enqueue adds no row"));
    }

    void waitingJobsFreezeAtRenderStartAndShareUnchangedState() {
        QTemporaryDir outputDir;
        QVERIFY(outputDir.isValid());
        const ExportSpec spec = makeSpec(outputDir);
        TestQueue queue;
        std::vector<const core::Project*> seen;
        QVector<QSize> seenSizes;
        queue.setJobExecutor([&seen, &seenSizes](const core::Project& aFrozen, const ExportSpec&,
                                     const QVector<media::AudioMixer::Track>&) {
            seen.push_back(&aFrozen);
            seenSizes.append(aFrozen.attribute().imageSize());
            ExportResult result;
            result.status = ExportStatus::Failed;
            result.error = ExportError{ExportError::InvalidSpec,
                                       QStringLiteral("refused"), QString()};
            return result;
        });
        QVERIFY(queue.enqueueJob(spec, {}, QStringLiteral("first.mp4")) == 0);
        QVERIFY(queue.enqueueJob(spec, {}, QStringLiteral("second.mp4")) == 1);
        QVERIFY(spinUntil([&queue] { return itemFinished(queue, 0) && itemFinished(queue, 1); }));
        check(seen.size() == 2 && seen[0] != nullptr && seen[0] == seen[1],
              QStringLiteral("consecutive jobs share one frozen in-memory document"));

        // An authored-state change invalidates the shared frozen copy.
        queue.project().attribute().setImageSize(QSize(64, 48));
        QVERIFY(queue.enqueueJob(spec, {}, QStringLiteral("third.mp4")) == 2);
        QVERIFY(spinUntil([&queue] { return itemFinished(queue, 2); }));
        check(seen.size() == 3 && seenSizes.size() == 3
                  && seenSizes.at(0) != QSize(64, 48)
                  && seenSizes.at(2) == QSize(64, 48),
              QStringLiteral("editing the document forces a newer frozen state"));
    }

    void waitingJobSeesEditsMadeBeforeItStarts() {
        QTemporaryDir outputDir;
        QVERIFY(outputDir.isValid());
        const ExportSpec spec = makeSpec(outputDir);
        TestQueue queue;
        queue.setPaused(true);
        int frozenChildCount = -1;
        queue.setJobExecutor([&frozenChildCount](const core::Project& aFrozen,
                                                 const ExportSpec&,
                                                 const QVector<media::AudioMixer::Track>&) {
            const core::ObjectNode* top = aFrozen.objectTree().topNode();
            frozenChildCount = top ? int(top->children().size()) : -1;
            ExportResult result;
            result.status = ExportStatus::Failed;
            result.error = ExportError{ExportError::InvalidSpec,
                                       QStringLiteral("refused"), QString()};
            return result;
        });
        QVERIFY(queue.enqueueJob(spec, {}, QStringLiteral("queued.mp4")) == 0);
        auto* extra = new core::FolderNode(QStringLiteral("added while waiting"));
        queue.root()->children().pushBack(extra);
        queue.setPaused(false);
        QVERIFY(spinUntil([&queue] { return itemFinished(queue, 0); }));
        check(frozenChildCount == 1,
              QStringLiteral("the job freezes the document when it starts rendering (%1)")
                  .arg(frozenChildCount));
    }

    void runningJobStaysFrozenWhileLiveDocumentIsEdited() {
        QTemporaryDir outputDir;
        QVERIFY(outputDir.isValid());
        const ExportSpec spec = makeSpec(outputDir);
        TestQueue queue;
        int frozenChildCount = -1;
        QString frozenName;
        queue.setJobExecutor([&queue, &frozenChildCount, &frozenName](
                                 const core::Project& aFrozen, const ExportSpec&,
                                 const QVector<media::AudioMixer::Track>&) {
            if (const core::ObjectNode* top = aFrozen.objectTree().topNode()) {
                frozenChildCount = int(top->children().size());
                if (!top->children().empty()) frozenName = top->children().front()->name();
            }
            // Simulate an edit reaching the live document after the clone was
            // taken. The frozen copy must keep the state captured at start.
            auto* added = new core::FolderNode(QStringLiteral("edited live"));
            queue.root()->children().pushBack(added);
            ExportResult result;
            result.status = ExportStatus::Failed;
            result.error = ExportError{ExportError::InvalidSpec,
                                       QStringLiteral("refused"), QString()};
            return result;
        });
        auto* original = new core::FolderNode(QStringLiteral("original"));
        queue.root()->children().pushBack(original);
        QVERIFY(queue.enqueueJob(spec, {}, QStringLiteral("running.mp4")) == 0);
        QVERIFY(spinUntil([&queue] { return itemFinished(queue, 0); }));
        check(frozenChildCount == 1 && frozenName == QStringLiteral("original"),
              QStringLiteral("the frozen copy holds the document state from render start"));
        check(queue.root()->children().size() == 2,
              QStringLiteral("the live document accepts edits while the clone renders"));
    }

    void frozenCloneCarriesAuthoredTimelineAndKeys() {
        QTemporaryDir outputDir;
        QVERIFY(outputDir.isValid());
        const ExportSpec spec = makeSpec(outputDir);
        TestQueue queue;

        auto* child = new core::FolderNode(QStringLiteral("child"));
        core::TimeLine& line = *child->timeLine();
        line.setChannelBaseValue(core::TimeKeyType_Move, 0, 42.0f);
        line.setChannelBaseValue(core::TimeKeyType_Shear, 0, 0.25f);
        core::ChannelTrack* outlineWidth =
            line.channelTrack(core::TimeKeyType_Outline, 0);
        QVERIFY(outlineWidth != nullptr);
        outlineWidth->insertKey(5, 12.0f);
        auto* ffd = new core::FFDKey();
        ffd->data().alloc(1);
        gl::Vector3 position;
        position.set(3.0f, 4.0f, 0.0f);
        ffd->data().write(&position, 1);
        QVERIFY(line.adoptKey(core::TimeKeyType_FFD, 3, ffd));
        queue.root()->children().pushBack(child);

        float frozenMove = 0.0f;
        float frozenShear = 0.0f;
        float frozenOutline = 0.0f;
        int frozenFfdCount = -1;
        queue.setJobExecutor([&](const core::Project& aFrozen, const ExportSpec&,
                                 const QVector<media::AudioMixer::Track>&) {
            const core::ObjectNode* top = aFrozen.objectTree().topNode();
            const core::ObjectNode* frozenChild =
                (top && !top->children().empty()) ? top->children().front() : nullptr;
            if (frozenChild && frozenChild->timeLine()) {
                const core::TimeLine& frozenLine = *frozenChild->timeLine();
                frozenMove = frozenLine.channelBaseValue(core::TimeKeyType_Move, 0);
                frozenShear = frozenLine.channelBaseValue(core::TimeKeyType_Shear, 0);
                if (const core::ChannelKey* key =
                        frozenLine.channelKey(core::TimeKeyType_Outline, 0, 5)) {
                    frozenOutline = key->value();
                }
                if (const core::FFDKey* ffdKey =
                        static_cast<const core::FFDKey*>(frozenLine.timeKey(core::TimeKeyType_FFD, 3))) {
                    frozenFfdCount = ffdKey->data().count();
                }
            }
            ExportResult result;
            result.status = ExportStatus::Failed;
            result.error = ExportError{ExportError::InvalidSpec,
                                       QStringLiteral("refused"), QString()};
            return result;
        });
        QVERIFY(queue.enqueueJob(spec, {}, QStringLiteral("clone.mp4")) == 0);
        QVERIFY(spinUntil([&queue] { return itemFinished(queue, 0); }));
        check(qFuzzyCompare(frozenMove, 42.0f)
                  && qFuzzyCompare(frozenShear, 0.25f)
                  && qFuzzyCompare(frozenOutline, 12.0f)
                  && frozenFfdCount == 1,
              QStringLiteral("the frozen clone carries authored channels and structural keys"));
    }

    void closedDocumentIsAStatedFailureAtStart() {
        QTemporaryDir outputDir;
        QVERIFY(outputDir.isValid());
        const ExportSpec spec = makeSpec(outputDir);
        NullAnimator animator;
        auto* project = new core::Project(QString(), animator, nullptr);
        project->objectTree().grabTopNode(new core::FolderNode(QStringLiteral("root")));
        gui::ExportQueue queue;
        queue.setPaused(true);
        bool ran = false;
        queue.setJobExecutor([&ran](const core::Project&, const ExportSpec&,
                                    const QVector<media::AudioMixer::Track>&) {
            ran = true;
            ExportResult result;
            result.status = ExportStatus::Failed;
            return result;
        });
        QVERIFY(queue.enqueue(project, spec, {}, QStringLiteral("closed.mp4")) == 0);
        delete project;
        queue.setPaused(false);
        QVERIFY(spinUntil([&queue] { return itemFinished(queue, 0); }));
        const gui::ExportQueue::Item* item = queue.itemAt(0);
        check(!ran, QStringLiteral("a closed document never invokes the renderer"));
        check(item && item->result.status == ExportStatus::Failed
                  && !item->result.error.message.isEmpty(),
              QStringLiteral("a closed document becomes a clear failed row"));
    }
};

QTEST_GUILESS_MAIN(TestExportQueue)

#include "export_queue.moc"
