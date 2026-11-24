#ifndef THR_PARALLELER_H
#define THR_PARALLELER_H

#include <list>
#include <memory>
#include "util/NonCopyable.h"
#include "thr/Task.h"
#include "thr/TaskQueue.h"
#include "thr/Worker.h"

namespace thr {

class Paralleler: private util::NonCopyable {
public:
    Paralleler(int aWorkerCount);

    void start(QThread::Priority aPriority = QThread::InheritPriority);

    // Stop and JOIN every worker, keeping the queue alive: a document's maps
    // cancel their queued tasks as they destruct (Paralleler::cancel), so the
    // queue must outlive them. Project teardown stops the workers FIRST and lets
    // the member destructor take the queue afterwards.
    void stopWorkers();

    void push(Task& aTask);
    void cancel(Task& aTask);
    void wakeAll();

private:
    TaskQueue mQueue;
    std::list<std::unique_ptr<Worker>> mWorkers;
    int mWorkerCount;
};

} // namespace thr

#endif // THR_PARALLELER_H
