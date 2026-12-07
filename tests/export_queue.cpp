// The queue's bookkeeping, without a GL context: enqueue, one at a time,
// finish in order, a result per item, retry, remove.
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
#include <QTemporaryDir>
#include <QTextStream>

#include <vector>

#include "XCAssert.h"
#include "ctrl/export/ExportJob.h"
#include "gui/AudioPlaybackWidget.h"
#include "gui/export/ExportQueue.h"
#include "gui/export/ExportQueueModel.h"

// The core library references the application's globals and one GUI-side audio
// loader stub (core/Project.cpp's .aemus sidecar path), even though this gate
// never loads a project.
XCAssertHandler* gXCAssertHandler = nullptr;
XCErrorHandler* gXCErrorHandler = nullptr;

using namespace ctrl::exporting;

static int failures = 0;

static void check(bool aOk, const char* aWhat) {
    QTextStream(stdout) << (aOk ? "PASS  " : "FAIL  ") << aWhat << "\n";
    if (!aOk) ++failures;
}

static bool spinUntil(const std::function<bool()>& aDone, int aTimeoutMs = 5000) {
    QElapsedTimer timer;
    timer.start();
    while (!aDone() && timer.elapsed() < aTimeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return aDone();
}

static bool itemFinished(const gui::ExportQueue& aQueue, int aIndex) {
    const gui::ExportQueue::Item* item = aQueue.itemAt(aIndex);
    return item && item->finished;
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    gui::ExportQueue queue;
    std::vector<int> finished;
    QObject::connect(&queue, &gui::ExportQueue::itemFinished,
                     [&finished](int aIndex) { finished.push_back(aIndex); });

    check(!queue.usedWorker(), "no share context means the inline path");
    check(queue.count() == 0 && !queue.running(), "a new queue is empty and idle");

    // The window's rows are the queue's rows: one model row per job, with the
    // state and the actions that apply to it.
    gui::ExportQueueModel model(&queue);

    // A job with no project fails in the planner, before a renderer exists - the
    // cheapest deterministic failure, and exactly the queue's concern here. The
    // output path is still this run's own: a fixed one is the name a concurrent
    // run would also write if the planner's refusal ever moved.
    QTemporaryDir outputDir;
    check(outputDir.isValid(), "a scratch directory for the job's output path");
    ExportSpec spec;
    spec.output.path = outputDir.filePath(QStringLiteral("never-written.mp4"));
    spec.output.overwrite = OverwritePolicy::KeepBoth;

    // The history hook: the queue reports EVERY concluded item, which is what
    // makes a job added straight to the queue reach the Exports panel.
    struct HookRecord { QString label; QString destination; ExportStatus status; };
    QVector<HookRecord> hookRecords;
    queue.setResultHook([&hookRecords](const gui::ExportQueue::Item& aItem) {
        hookRecords.append({aItem.label, aItem.destinationLabel, aItem.result.status});
    });

    const int first = queue.enqueue(nullptr, spec, {}, QStringLiteral("first.mp4"),
                                    QStringLiteral("Video"));
    const int second = queue.enqueue(nullptr, spec, {}, QStringLiteral("second.mp4"),
                                     QStringLiteral("Video"));
    check(first == 0 && second == 1 && queue.count() == 2,
          "enqueue returns the item's index");
    check(queue.itemAt(0) && queue.itemAt(0)->label == QStringLiteral("first.mp4"),
          "the item keeps the caller's label");

    check(spinUntil([&]() { return itemFinished(queue, 0) && itemFinished(queue, 1); }),
          "both items finish");
    check(finished.size() == 2 && finished[0] == 0 && finished[1] == 1,
          "each item finishes once, in order");
    check(hookRecords.size() == 2,
          "the result hook saw both finished items (the history's feed)");
    check(!hookRecords.isEmpty() && hookRecords.first().destination
              == QStringLiteral("Video")
              && hookRecords.first().status == ExportStatus::Failed,
          "with the destination label and the real status");
    check(!queue.running() && queue.runningIndex() == -1,
          "the queue is idle afterwards");
    check(queue.runningLabel().isEmpty() && queue.runningProgress() < 0.0,
          "and the live label/progress are cleared");

    for (int i = 0; i < 2; ++i) {
        const gui::ExportQueue::Item* item = queue.itemAt(i);
        check(item && item->result.status == ExportStatus::Failed,
              QStringLiteral("item %1 holds a Failed result").arg(i).toUtf8().constData());
        check(item && item->result.error.code == ExportError::InvalidSpec,
              QStringLiteral("item %1 carries the planner's code, not a queue fallback")
                  .arg(i)
                  .toUtf8()
                  .constData());
    }

    check(model.rowCount() == 2, "the model shows one row per job");
    {
        const QModelIndex row0 = model.index(0, 0);
        const QModelIndex row1 = model.index(1, 0);
        check(model.data(row0, gui::ExportQueueModel::LabelRole).toString()
                  == QStringLiteral("first.mp4"),
              "the row carries the file's label");
        check(model.data(row0, gui::ExportQueueModel::StatusRole).toString()
                  == QStringLiteral("failed"),
              QStringLiteral("a failed job says so (%1)")
                  .arg(model.data(row0, gui::ExportQueueModel::StatusRole).toString())
                  .toUtf8()
                  .constData());
        check(model.data(row0, gui::ExportQueueModel::CanRetryRole).toBool()
                  && model.data(row0, gui::ExportQueueModel::CanRemoveRole).toBool()
                  && !model.data(row0, gui::ExportQueueModel::CanCancelRole).toBool(),
              "a finished row offers Retry and Remove, and no Cancel");
        check(!model.data(row0, gui::ExportQueueModel::CanRevealRole).toBool(),
              "a job that wrote no file has no output to reveal");
        check(model.data(row1, gui::ExportQueueModel::StatusRole).toString()
                  == QStringLiteral("failed"),
              "the second row has its own state");
        check(model.summary().contains(QStringLiteral("2 failed")),
              QStringLiteral("the summary says the two jobs FAILED, not 'finished' (%1)")
                  .arg(model.summary())
                  .toUtf8()
                  .constData());
    }

    // A retry re-runs the SAME row: one row per job, not a failed row beside a
    // duplicate. Its position is kept, so it runs in the order it is shown.
    queue.retryAt(0);
    check(queue.count() == 2, "a retry does not append a duplicate row");
    check(spinUntil([&]() { return itemFinished(queue, 0); }),
          "the retried row runs again");
    check(finished.size() == 3 && finished[2] == 0,
          "and reports its own index");
    check(queue.itemAt(0) && queue.itemAt(0)->finished,
          "the row is finished again");
    check(model.rowCount() == 2, "and the model still shows one row per job");

    // Pending items cannot outlive the window that queued them: clearPending()
    // removes them and leaves the finished records.
    queue.retryAt(0); // pending again
    check(queue.count() == 2 && !queue.itemAt(0)->finished,
          "a retried row is pending until it runs");
    // (The pending row may already have started, so its action set is either
    // Cancel or Remove; what must hold is that Retry is gone.)
    {
        const QVariant canRetry =
            model.data(model.index(0, 0), gui::ExportQueueModel::CanRetryRole);
        check(!canRetry.toBool(), "a waiting/running row offers no Retry");
    }
    queue.clearPending();
    check(queue.count() == 1, QStringLiteral("clearPending drops the waiting row (%1 left)")
                                  .arg(queue.count())
                                  .toUtf8()
                                  .constData());

    queue.removeAt(0);
    check(queue.count() == 0, "a finished item can be forgotten");

    // A NEW window starts a NEW queue session: its opener drops the finished
    // rows (the record lives in the Exports dock's history).
    queue.enqueue(nullptr, spec, {}, QStringLiteral("session.mp4"));
    check(spinUntil([&]() { return itemFinished(queue, 0); }),
          "one more job finishes");
    check(queue.count() == 1, "and leaves a finished row");
    queue.clearFinished();
    check(queue.count() == 0, "clearFinished drops the finished row");
    queue.removeAt(0);
    queue.removeAt(0);
    check(queue.count() == 0, "removing past the end is a no-op");


    // A paused queue starts nothing until it is resumed.
    {
        gui::ExportQueue held;
        held.setPaused(true);
        check(held.paused(), "a queue can be paused");
        held.enqueue(nullptr, spec, {}, QStringLiteral("held.mp4"));
        QElapsedTimer wait;
        wait.start();
        while (wait.elapsed() < 400) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        check(!held.running() && !itemFinished(held, 0),
              "a paused queue starts nothing");
        bool heldFinished = false;
        QObject::connect(&held, &gui::ExportQueue::itemFinished, &held,
                         [&heldFinished](int) { heldFinished = true; });
        held.setPaused(false);
        check(spinUntil([&]() { return heldFinished; }),
              "resuming starts the held job");
    }

    // A WAITING job can be moved among the waiting jobs; the moved one runs first.
    {
        gui::ExportQueue ordered;
        ordered.setPaused(true);
        ordered.enqueue(nullptr, spec, {}, QStringLiteral("one.mp4"));
        ordered.enqueue(nullptr, spec, {}, QStringLiteral("two.mp4"));
        ordered.moveUp(1);
        check(ordered.itemAt(0) && ordered.itemAt(0)->label == QStringLiteral("two.mp4")
                  && ordered.itemAt(1) && ordered.itemAt(1)->label == QStringLiteral("one.mp4"),
              "moveUp puts the second waiting job first");
        QStringList runOrder;
        QObject::connect(&ordered, &gui::ExportQueue::itemFinished, &ordered,
                         [&ordered, &runOrder](int aIndex) {
                             const gui::ExportQueue::Item* item = ordered.itemAt(aIndex);
                             runOrder << (item ? item->label : QString());
                         });
        ordered.setPaused(false);
        check(spinUntil([&]() { return ordered.count() == 2 && itemFinished(ordered, 0)
                                       && itemFinished(ordered, 1); }),
              "both reordered jobs run");
        check(runOrder == (QStringList{QStringLiteral("two.mp4"), QStringLiteral("one.mp4")}),
              QStringLiteral("in the moved order (%1)")
                  .arg(runOrder.join(QStringLiteral(", ")))
                  .toUtf8()
                  .constData());
    }


    // The model's move roles and paused proxy, on a held queue: the page's
    // buttons are driven by exactly these.
    {
        gui::ExportQueue held;
        held.setPaused(true);
        held.enqueue(nullptr, spec, {}, QStringLiteral("first.mp4"));
        held.enqueue(nullptr, spec, {}, QStringLiteral("second.mp4"));
        gui::ExportQueueModel heldModel(&held);
        check(heldModel.rowCount() == 2, "the held model has two rows");
        check(heldModel.paused(), "and reports the paused queue");
        const auto role = [&heldModel](int aRow, int aRole) {
            return heldModel.data(heldModel.index(aRow, 0), aRole);
        };
        check(!role(0, gui::ExportQueueModel::CanMoveUpRole).toBool()
                  && role(0, gui::ExportQueueModel::CanMoveDownRole).toBool(),
              "the first waiting row can move down only");
        check(role(1, gui::ExportQueueModel::CanMoveUpRole).toBool()
                  && !role(1, gui::ExportQueueModel::CanMoveDownRole).toBool(),
              "the last can move up only");
        heldModel.moveUpAt(1);
        check(role(0, gui::ExportQueueModel::LabelRole).toString()
                  == QStringLiteral("second.mp4"),
              "the model's move action reorders the rows");
        heldModel.moveDownAt(0);
        check(role(0, gui::ExportQueueModel::LabelRole).toString()
                  == QStringLiteral("first.mp4"),
              "and the other direction restores it");
    }

    // The drag path: one move for a whole drag, not N swaps. A range that is
    // not entirely waiting rows is refused (the grip is only drawn on waiting
    // rows, but a drag can still land elsewhere).
    {
        gui::ExportQueue dragged;
        dragged.setPaused(true);
        dragged.enqueue(nullptr, spec, {}, QStringLiteral("A.mp4"));
        dragged.enqueue(nullptr, spec, {}, QStringLiteral("B.mp4"));
        dragged.enqueue(nullptr, spec, {}, QStringLiteral("C.mp4"));
        dragged.enqueue(nullptr, spec, {}, QStringLiteral("D.mp4"));
        const auto order = [&dragged]() {
            QStringList out;
            for (int i = 0; i < dragged.count(); ++i)
                out << (dragged.itemAt(i) ? dragged.itemAt(i)->label : QString());
            return out;
        };
        dragged.moveTo(0, 2);
        check(order() == (QStringList{QStringLiteral("B.mp4"), QStringLiteral("C.mp4"), QStringLiteral("A.mp4"), QStringLiteral("D.mp4")}),
              QStringLiteral("moveTo carries a row down past two others (%1)")
                  .arg(order().join(QStringLiteral(", ")))
                  .toUtf8().constData());
        dragged.moveTo(3, 1);
        check(order() == (QStringList{QStringLiteral("B.mp4"), QStringLiteral("D.mp4"), QStringLiteral("C.mp4"), QStringLiteral("A.mp4")}),
              QStringLiteral("and up past two others (%1)")
                  .arg(order().join(QStringLiteral(", ")))
                  .toUtf8().constData());
        dragged.moveTo(1, 1);
        check(order() == (QStringList{QStringLiteral("B.mp4"), QStringLiteral("D.mp4"), QStringLiteral("C.mp4"), QStringLiteral("A.mp4")}),
              "moving onto itself changes nothing");
        dragged.moveTo(-1, 2);
        dragged.moveTo(0, 9);
        check(order() == (QStringList{QStringLiteral("B.mp4"), QStringLiteral("D.mp4"), QStringLiteral("C.mp4"), QStringLiteral("A.mp4")}),
              "an out-of-range move is refused");
        gui::ExportQueueModel dragModel(&dragged);
        dragModel.moveTo(0, 3);
        check(order() == (QStringList{QStringLiteral("D.mp4"), QStringLiteral("C.mp4"), QStringLiteral("A.mp4"), QStringLiteral("B.mp4")}),
              QStringLiteral("the model delegates the drag move (%1)")
                  .arg(order().join(QStringLiteral(", ")))
                  .toUtf8().constData());
    }

    QTextStream(stdout) << (failures == 0 ? "PASS" : "FAIL") << " export_queue (" << failures
                        << " failures)\n";
    return failures == 0 ? 0 : 1;
}
