// Copyright (C) 2016 The Qt Company Ltd.
// Copyright (C) 2016 Intel Corporation.
// Copyright (C) 2026 Tasuku Suzuki.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

// QThread on Zephyr's native threads (k_thread).
//
// The structure follows qthread_unix.cpp.  POSIX threads are optional in
// Zephyr and do not cover every thread: pthread_cleanup_push() and
// pthread_setspecific() fail on a thread not made by pthread_create(), which
// includes the main thread.  A k_thread is every thread, so this backend works
// whichever thread starts, waits for or adopts a QThread.
//
// Like qeventdispatcher_zephyr.cpp, this file includes <zephyr/kernel.h> and is
// therefore built in Stage 2, inside the Zephyr application (zephyr-module).
// QMutex and QWaitCondition stay the Unix ones in Stage 1; Zephyr's POSIX
// semaphores, mutexes and condition variables work on any thread.
//
// Differences from the Unix backend:
// - A thread that Qt adopted (one not started by QThread) is released when it
//   ends only if it is a POSIX thread (pthread_create(), and so std::thread and
//   thrd_create()): Zephyr runs pthread key destructors then, as Unix does.
//   Any other k_thread has no thread-exit hook and keeps its QThreadData until
//   the program ends.  The main thread is released at exit, as on Unix.
// - terminate() aborts the thread at once (k_thread_abort());
//   setTerminationEnabled() has no effect.
// - QThread priorities map onto the preemptible priorities around
//   CONFIG_MAIN_THREAD_PRIORITY (see zephyrPriority()).

#include "qthread.h"
#include "qthread_p.h"

#include <private/qcoreapplication_p.h>
#include "qdebug.h"
#include "qthreadstorage.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/slist.h>

#include <pthread.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <new>

QT_BEGIN_NAMESPACE

#if QT_CONFIG(thread)

static_assert(sizeof(k_tid_t) <= sizeof(Qt::HANDLE));

#ifdef CONFIG_QT_THREAD_STACK_SIZE
static constexpr size_t DefaultStackSize = CONFIG_QT_THREAD_STACK_SIZE;
#else
static constexpr size_t DefaultStackSize = 65536;
#endif

// See qthread_unix.cpp for the three steps of QThreadData destruction
// (finish(), cleanup(), deref & delete).  For a QThread, cleanup() and the
// deref run at the end of the k_thread entry function; for an adopted POSIX
// thread, from a pthread key destructor, as on Unix.

Q_CONSTINIT static thread_local QThreadData *tlsThreadData = nullptr;

static void destroy_current_thread_data(QThreadData *data)
{
    QThread *thread = data->thread.loadAcquire();
    QThreadPrivate *thread_p = static_cast<QThreadPrivate *>(QObjectPrivate::get(thread));

    if (data->isAdopted) {
        // Zephyr has no exit() that would run this: QtCore is never unloaded.
        thread_p->finish(false);
        if constexpr (!QT_CONFIG(broken_threadlocal_dtors))
            thread_p->cleanup();
    } else if constexpr (!QT_CONFIG(broken_threadlocal_dtors)) {
        thread_p->cleanup();
    }
}

static void deref_current_thread_data(QThreadData *data)
{
    // the QThread object may still have a reference, so this may not delete
    data->deref();
    tlsThreadData = nullptr;
}

static void destroy_auxiliary_thread_data(void *p)
{
    auto data = static_cast<QThreadData *>(p);
    destroy_current_thread_data(data);
    deref_current_thread_data(data);
}

namespace {
struct QThreadDataDestroyer
{
    pthread_key_t key;
    QThreadDataDestroyer() noexcept
    {
        pthread_key_create(&key, &destroy_auxiliary_thread_data);
    }
    ~QThreadDataDestroyer()
    {
        // running global static destructors upon ::exit()
        if (QThreadData *data = tlsThreadData)
            deref_current_thread_data(data);
        pthread_key_delete(key);
    }

    struct EarlyMainThread {
        EarlyMainThread() { QThreadStoragePrivate::init(); }
        ~EarlyMainThread()
        {
            // running function-local destructors upon ::exit()
            if (QThreadData *data = tlsThreadData)
                destroy_current_thread_data(data);
        }
    };
};
}
#if QT_SUPPORTS_INIT_PRIORITY
Q_DECL_INIT_PRIORITY(10)
#endif
static QThreadDataDestroyer threadDataDestroyer; // intentional non-trivial init & destruction

static void set_thread_data(QThreadData *data) noexcept
{
    if (data) {
        static QThreadDataDestroyer::EarlyMainThread currentThreadCleanup;
        // Only a POSIX thread has keys: on the others (the main thread, and
        // a QThread, which is a k_thread and cleans up at the end of
        // threadEntry()) this fails with EINVAL and changes nothing.
        pthread_setspecific(threadDataDestroyer.key, data);
    }
    tlsThreadData = data;
}

void QThreadData::clearCurrentThreadData()
{
    set_thread_data(nullptr);
}

QThreadData *QThreadData::currentThreadData() noexcept
{
    return tlsThreadData;
}

QThreadData *QThreadData::createCurrentThreadData()
{
    Q_ASSERT(!currentThreadData());
    std::unique_ptr data = std::make_unique<QThreadData>();

    // This needs to be called prior to new QAdoptedThread() to avoid
    // recursion (see qobject.cpp).
    set_thread_data(data.get());

    QT_TRY {
        data->thread.storeRelease(new QAdoptedThread(data.get()));
    } QT_CATCH(...) {
        clearCurrentThreadData();
        QT_RETHROW;
    }
    return data.release();
}

void QAdoptedThread::init()
{
}

/*
   The k_thread of a QThread, and its stack.

   A thread cannot free its own stack.  When the entry function returns, the
   thread queues its ZephyrThread on exitedThreads; the system work queue, and
   every QThread::start() before it allocates (as Zephyr's pthread_create()
   recycles greedily), join it and free the stack.  A queued thread has nothing
   left to run but the return from its entry function, so the join is short.
*/

namespace {
struct ZephyrThread
{
    struct k_thread thread;     // first: the k_tid_t of the thread points here
    k_thread_stack_t *stack = nullptr;
    sys_snode_t node = {};
};
}

Q_CONSTINIT static struct k_spinlock exitedLock = {};
Q_CONSTINIT static sys_slist_t exitedThreads = {};

static void reapExitedThreads()
{
    k_spinlock_key_t key = k_spin_lock(&exitedLock);
    sys_slist_t pending = exitedThreads;
    sys_slist_init(&exitedThreads);
    k_spin_unlock(&exitedLock, key);

    while (sys_snode_t *node = sys_slist_get(&pending)) {
        auto *t = CONTAINER_OF(node, ZephyrThread, node);
        k_thread_join(&t->thread, K_FOREVER);
        k_thread_stack_free(t->stack);
        delete t;
    }
}

static struct k_work *reapWork()
{
    static struct Work {
        struct k_work work;
        Work() { k_work_init(&work, [](struct k_work *) { reapExitedThreads(); }); }
    } w;
    return &w.work;
}

static void retireThread(ZephyrThread *t)
{
    k_spinlock_key_t key = k_spin_lock(&exitedLock);
    sys_slist_append(&exitedThreads, &t->node);
    k_spin_unlock(&exitedLock, key);
    k_work_submit(reapWork());
}

static ZephyrThread *zephyrThread(Qt::HANDLE id)
{
    return CONTAINER_OF(static_cast<k_tid_t>(id), ZephyrThread, thread);
}

// Zephyr: a lower number is a higher priority; 0 .. CONFIG_NUM_PREEMPT_PRIORITIES - 1
// are the preemptible priorities an application uses.  NormalPriority is the
// priority of main(); the others step away from it and are clamped to that
// range, so with the default CONFIG_MAIN_THREAD_PRIORITY=0 the priorities above
// NormalPriority are all 0.
static int zephyrPriority(QThread::Priority priority)
{
    const int lowest = K_LOWEST_APPLICATION_THREAD_PRIO;
    const int normal = CONFIG_MAIN_THREAD_PRIORITY;
    int prio;
    switch (priority) {
    case QThread::IdlePriority:
        return lowest;
    case QThread::LowestPriority:
        prio = normal + 2;
        break;
    case QThread::LowPriority:
        prio = normal + 1;
        break;
    case QThread::NormalPriority:
        prio = normal;
        break;
    case QThread::HighPriority:
        prio = normal - 1;
        break;
    case QThread::HighestPriority:
        prio = normal - 2;
        break;
    case QThread::TimeCriticalPriority:
        return 0;
    case QThread::InheritPriority:
    default:
        return k_thread_priority_get(k_current_get());
    }
    return std::clamp(prio, 0, lowest);
}

static void setCurrentThreadName(QThread *thr, QString &objectName)
{
#ifdef CONFIG_THREAD_NAME
    const QByteArray name = Q_LIKELY(objectName.isEmpty())
            ? QByteArray(thr->metaObject()->className())
            : std::exchange(objectName, {}).toLocal8Bit();
    k_thread_name_set(k_current_get(), name.constData());
#else
    Q_UNUSED(thr);
    objectName.clear();
#endif
}

/*
   QThreadPrivate
*/

static void threadEntry(void *p1, void *, void *)
{
    QThreadPrivate::start(p1);

    // What a pthread key destructor does on Unix: cleanup() and the deref.
    if (QThreadData *data = tlsThreadData) {
        destroy_current_thread_data(data);
        deref_current_thread_data(data);
    }
    retireThread(CONTAINER_OF(k_current_get(), ZephyrThread, thread));
}

void *QThreadPrivate::start(void *arg)
{
    QThread *thr = reinterpret_cast<QThread *>(arg);
    QThreadData *data = QThreadData::get2(thr);

    // this ensures the thread-local is created as early as possible
    set_thread_data(data);

    // If a QThread is restarted, reuse the QBindingStatus, too
    data->reuseBindingStatusForNewNativeThread();

    {
        QMutexLocker locker(&thr->d_func()->mutex);

        // threadId is set, and the reference this thread holds on data is
        // taken, in QThread::start()
        Q_ASSERT(data->threadId.loadRelaxed() == QThread::currentThreadId());

        data->quitNow = thr->d_func()->exited;
    }

    setCurrentThreadName(thr, thr->d_func()->objectName);

    data->ensureEventDispatcher();
    data->eventDispatcher.loadRelaxed()->startingUp();

    emit thr->started(QThread::QPrivateSignal());

    thr->run();

    thr->d_func()->finish(false);
    return nullptr;
}

void QThreadPrivate::finish(bool calledFromExit)
{
    QThreadPrivate *d = this;
    QThread *thr = q_func();

    QMutexLocker locker(&d->mutex);

    d->threadState = QThreadPrivate::Finishing;
    locker.unlock();
    emit thr->finished(QThread::QPrivateSignal());
    // The deferred deletes of this thread, which is not the current one when
    // terminate() calls this (as in qthread_win.cpp).
    QCoreApplicationPrivate::sendPostedEvents(nullptr, QEvent::DeferredDelete, d->data);

    QThreadStoragePrivate::finish(&d->data->tls, calledFromExit);

    if constexpr (QT_CONFIG(broken_threadlocal_dtors))
        cleanup();
}

void QThreadPrivate::cleanup()
{
    QThreadPrivate *d = this;

    QMutexLocker locker(&d->mutex);
    d->priority = QThread::InheritPriority;

    QAbstractEventDispatcher *eventDispatcher = d->data->eventDispatcher.loadRelaxed();
    if (eventDispatcher) {
        d->data->eventDispatcher = nullptr;
        locker.unlock();
        eventDispatcher->closingDown();
        delete eventDispatcher;
        locker.relock();
    }

    d->interruptionRequested.store(false, std::memory_order_relaxed);

    d->wakeAll();
}

// Caller must lock the mutex
inline void QThreadPrivate::wakeAll()
{
    threadState = QThreadPrivate::Finished;
    if (waiters)
        thread_done.wakeAll();
}

// Caller must lock the mutex.  Returns once cleanup() has run on the thread;
// the k_thread itself may still be returning from its entry function then
// (its stack is freed later, see reapExitedThreads()).
bool QThreadPrivate::wait(QMutexLocker<QMutex> &locker, QDeadlineTimer deadline)
{
    Q_ASSERT(threadState != QThreadPrivate::Finished);
    Q_ASSERT(locker.isLocked());

    bool result = false;
    ++waiters;
    for (;;) {
        if (!thread_done.wait(locker.mutex(), deadline))
            break;      // timed out
        result = threadState == QThreadPrivate::Finished;
        if (result)
            break;      // success
    }
    --waiters;
    return result;
}

// Caller must lock the mutex
void QThreadPrivate::setPriority(QThread::Priority threadPriority)
{
    priority = threadPriority;
    if (const auto id = data->threadId.loadRelaxed())
        k_thread_priority_set(static_cast<k_tid_t>(id), zephyrPriority(threadPriority));
}

void QThreadPrivate::setQualityOfServiceLevel(QThread::QualityOfService qosLevel)
{
    // No such functionality on Zephyr. We promise "no effect".
    serviceLevel = qosLevel;
}

/**************************************************************************
 ** QThread
 *************************************************************************/

Qt::HANDLE QThread::currentThreadIdImpl() noexcept
{
    return static_cast<Qt::HANDLE>(k_current_get());
}

int QThread::idealThreadCount() noexcept
{
    return int(arch_num_cpus());
}

void QThread::yieldCurrentThread()
{
    k_yield();
}

#endif // QT_CONFIG(thread)

void QThread::sleep(std::chrono::nanoseconds nsec)
{
    if (nsec.count() > 0)
        k_sleep(K_NSEC(nsec.count()));
}

void QThread::sleep(unsigned long secs)
{
    sleep(std::chrono::seconds{secs});
}

void QThread::msleep(unsigned long msecs)
{
    sleep(std::chrono::milliseconds{msecs});
}

void QThread::usleep(unsigned long usecs)
{
    sleep(std::chrono::microseconds{usecs});
}

#if QT_CONFIG(thread)

void QThread::start(Priority priority)
{
    Q_D(QThread);
    QMutexLocker locker(&d->mutex);

    if (d->threadState == QThreadPrivate::Finishing)
        d->wait(locker, QDeadlineTimer::Forever);

    if (d->threadState == QThreadPrivate::Running)
        return;

    d->threadState = QThreadPrivate::Running;
    d->returnCode = 0;
    d->exited = false;
    d->interruptionRequested.store(false, std::memory_order_relaxed);
    d->terminated = false;
    d->priority = priority;

    // avoid interacting with the binding system
    d->objectName = d->extraData ? d->extraData->objectName.valueBypassingBindings()
                                 : QString();

    reapExitedThreads();

    const size_t stackSize = d->stackSize > 0 ? size_t(d->stackSize) : DefaultStackSize;
    auto *t = new (std::nothrow) ZephyrThread;
    if (t)
        t->stack = k_thread_stack_alloc(stackSize, 0);
    if (!t || !t->stack) {
        qWarning("QThread::start: Cannot allocate a %zu-byte thread stack", stackSize);
        delete t;
        d->threadState = QThreadPrivate::NotStarted;
        return;
    }

    // Created suspended, so that threadId is set and the reference taken
    // before the thread runs (terminate() may abort it at any point after).
    k_tid_t tid = k_thread_create(&t->thread, t->stack, stackSize, threadEntry,
                                  this, nullptr, nullptr, zephyrPriority(priority),
                                  0, K_FOREVER);
    d->data->threadId.storeRelaxed(static_cast<Qt::HANDLE>(tid));
    d->data->ref();         // released at the end of threadEntry(), or by terminate()
    k_thread_start(tid);
}

void QThread::terminate()
{
    Q_D(QThread);
    QMutexLocker locker(&d->mutex);

    const auto id = d->data->threadId.loadRelaxed();
    if (!id || d->threadState != QThreadPrivate::Running)
        return;

    if (d->terminated) // don't try again, avoids killing the wrong thread on threadId reuse (ABA)
        return;

    if (d->data == tlsThreadData) {
        qWarning("QThread::terminate: A thread cannot terminate itself on Zephyr");
        return;
    }

    d->terminated = true;
    k_thread_abort(static_cast<k_tid_t>(id));

    // The thread will not run finish() or cleanup() itself; do it here, as
    // qthread_win.cpp does after TerminateThread().
    locker.unlock();
    d->finish();
    if constexpr (!QT_CONFIG(broken_threadlocal_dtors))
        d->cleanup();
    d->data->deref();       // the reference QThread::start() took
    retireThread(zephyrThread(id));
}

void QThread::setTerminationEnabled(bool enabled)
{
    QThread *thr = currentThread();
    Q_ASSERT_X(thr != nullptr, "QThread::setTerminationEnabled()",
               "Current thread was not started with QThread.");
    Q_UNUSED(thr);
    Q_UNUSED(enabled);
}

#endif // QT_CONFIG(thread)

QT_END_NAMESPACE
