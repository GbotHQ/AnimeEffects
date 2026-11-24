#include <QMutexLocker>
#include "thr/TaskQueue.h"

namespace thr {

TaskQueue::TaskQueue(): mTaskList(), mLock(), mCondition(), mCondLock() {}

void TaskQueue::push(Task& aTask) {
    QMutexLocker locker(&mLock);
    aTask.setIdle();
    mTaskList.push_back(&aTask);
}

void TaskQueue::removeAll(Task& aTask) {
    QMutexLocker locker(&mLock);
    mTaskList.removeAll(&aTask);
}

Task* TaskQueue::waitPop(unsigned long aMSec) {
    mLock.lock();

    // wait if empty
    if (mTaskList.empty()) {
        mLock.unlock();

        // sleep
        QMutexLocker condLocker(&mCondLock);
        mCondition.wait(&mCondLock, aMSec);
        return nullptr;
    }

    // pop task, and mark it RUNNING while the queue lock still excludes a
    // canceller: Paralleler::cancel() removes a queued task and waits only for a
    // RUNNING one, so a pop that unlocked before setRun let the task be freed in
    // the gap and then run on freed memory. Lock order is queue -> task here and
    // in cancel (removeAll, then setCancel/wait), so the two cannot deadlock.
    Task* task = mTaskList.front();
    mTaskList.pop_front();
    task->setRun();

    mLock.unlock();
    return task;
}

void TaskQueue::wakeAll() {
    QMutexLocker condLocker(&mCondLock);
    mCondition.wakeAll();
}

} // namespace thr
