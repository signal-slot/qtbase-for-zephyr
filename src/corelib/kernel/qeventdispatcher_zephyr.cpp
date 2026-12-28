// Copyright (C) 2025 The Qt Company Ltd.
// Copyright (C) 2026 Tasuku Suzuki.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "qeventdispatcher_zephyr_p.h"

#include <QtCore/qcoreapplication.h>
#include <QtCore/qsocketnotifier.h>
#include <QtCore/qvarlengtharray.h>
#include <QtCore/qthread.h>
#include <QtCore/private/qcoreapplication_p.h>
#include <QtCore/private/qthread_p.h>

// Weak hook -- Stage 2 GUI apps provide a strong definition that
// forwards to QWindowSystemInterface::sendWindowSystemEvents() so QPA
// window-system events (mouse, key, expose) end up at QWindow::event().
// Without it those events sit on the QPA queue while our dispatcher
// only drains QObject posted events + Zephyr timers.
extern "C" __attribute__((weak)) void qzephyr_drain_qpa_events();

#include <zephyr/kernel.h>
#ifdef CONFIG_QT_EVENT_DISPATCHER_WAIT_ON_SOCKETS
#include <errno.h>
#include <zephyr/sys/fdtable.h>
#include <zephyr/zvfs/eventfd.h>
#endif

#include <poll.h>
#include <chrono>
#include <limits>

QT_BEGIN_NAMESPACE

using namespace std::chrono;

// qthread_unix.cpp normally provides these QThread / QThreadPrivate
// definitions, but that TU is excluded from the Zephyr build (it pulls
// in pthread / select / poll).  Their absence is what
// QCoreApplication's ctor trips over: it calls createEventDispatcher()
// while wiring the main thread, and without a real definition the
// linker just leaves the symbol unresolved.  Provide the Zephyr-flavoured
// versions here so QCoreApplication boots cleanly.
//
// With FEATURE_thread, QThread::sleep() is in qthread_zephyr.cpp; only the
// dispatcher comes from here, one QEventDispatcherZephyr per thread.
QAbstractEventDispatcher *QThreadPrivate::createEventDispatcher(QThreadData *)
{
    return new QEventDispatcherZephyr;
}

#if !QT_CONFIG(thread)
void QThread::sleep(std::chrono::nanoseconds ns)
{
    const auto ms = duration_cast<milliseconds>(ns).count();
    if (ms > 0)
        k_msleep(static_cast<int32_t>(qMin<qint64>(ms, std::numeric_limits<int32_t>::max())));
}
#endif

// k_timer carries a single user_data void*; we stash the ZephyrTimerInfo
// pointer there so the expiry callback (runs in ISR context) can flag the
// timer for the dispatcher to pick up on its next iteration.
void QEventDispatcherZephyrPrivate::timerCallback(k_timer *timer)
{
    auto *info = static_cast<ZephyrTimerInfo *>(k_timer_user_data_get(timer));
    if (info)
        info->expired.storeRelaxed(1);
}

QEventDispatcherZephyrPrivate::QEventDispatcherZephyrPrivate()
{
    k_poll_signal_init(&wakeupSignal);
    k_poll_event_init(&wakeupEvent, K_POLL_TYPE_SIGNAL,
                      K_POLL_MODE_NOTIFY_ONLY, &wakeupSignal);
#ifdef CONFIG_QT_EVENT_DISPATCHER_WAIT_ON_SOCKETS
    // Wake-up via an eventfd, so that poll() can wait for it and for the
    // sockets at the same time.  NONBLOCK: wakeUp() never waits for a full
    // counter.  Note that zvfs_eventfd_write() takes a mutex, so wakeUp()
    // cannot be called from an ISR with this option.
    wakeFd = zvfs_eventfd(0, ZVFS_EFD_NONBLOCK);
    if (wakeFd < 0)
        qWarning("QEventDispatcherZephyr: zvfs_eventfd() failed (errno %d); raise "
                 "CONFIG_ZVFS_EVENTFD_ADD_SIZE_QT_EVENT_DISPATCHER (one per thread with an "
                 "event dispatcher).  Waits are polled every 5 ms.", errno);
#endif
}

QEventDispatcherZephyrPrivate::~QEventDispatcherZephyrPrivate()
{
#ifdef CONFIG_QT_EVENT_DISPATCHER_WAIT_ON_SOCKETS
    if (wakeFd >= 0)
        zvfs_close(wakeFd);
#endif
    for (ZephyrTimerInfo *info : std::as_const(timerDict)) {
        k_timer_stop(&info->timer);
        delete info;
    }
    timerDict.clear();
    // The dispatcher is being destroyed, so the kernel can no longer reach
    // these timers -- the storage that was kept alive for recycling (retired
    // but not-yet-recycled, plus the idle free pool) is finally released.
    qDeleteAll(pendingRecycle);
    pendingRecycle.clear();
    qDeleteAll(freePool);
    freePool.clear();
}

int QEventDispatcherZephyrPrivate::dispatchTimers()
{
    int n = 0;
    // Snapshot the timer *ids* (values, not pointers) so a slot in a
    // prior iteration that unregisters a timer cannot leave a dangling
    // pointer in our walk list.  Re-lookup each id fresh per iteration
    // and skip if it has been unregistered since the snapshot.
    const QList<Qt::TimerId> snapshot = timerDict.keys();
    for (Qt::TimerId id : snapshot) {
        auto it = timerDict.constFind(id);
        if (it == timerDict.cend())
            continue;
        ZephyrTimerInfo *info = it.value();
        if (!info->expired.fetchAndStoreRelaxed(0))
            continue;
        if (!info->obj)
            continue;
        QTimerEvent ev(qToUnderlying(id));
        QCoreApplication::sendEvent(info->obj, &ev);
        ++n;
    }
    return n;
}

QEventDispatcherZephyr::QEventDispatcherZephyr(QObject *parent)
    : QAbstractEventDispatcherV2(*new QEventDispatcherZephyrPrivate, parent)
{
}

QEventDispatcherZephyr::QEventDispatcherZephyr(QEventDispatcherZephyrPrivate &dd, QObject *parent)
    : QAbstractEventDispatcherV2(dd, parent)
{
}

QEventDispatcherZephyr::~QEventDispatcherZephyr() = default;

bool QEventDispatcherZephyr::processEvents(QEventLoop::ProcessEventsFlags flags)
{
    Q_D(QEventDispatcherZephyr);

    // Quiescent point: recycle any timers retired during a previous iteration.
    // By now k_timer_stop() has settled and no timer-ISR work references them,
    // so their storage can safely re-enter the free pool for reuse.
    d->recyclePending();

    // As in QEventDispatcherUNIX: an interrupt() ends the wait of this call,
    // it does not skip it. QEventLoop::exit() interrupts, and the flag is
    // still set when the loop has returned; returning here then made the next
    // processEvents() deliver nothing, not even posted events.
    d->interrupt.storeRelaxed(0);

    emit awake();

    auto *thisThreadData = QThreadData::current();
    // Drain QPA window-system events first (mouse / key / expose); they
    // arrive from the input thread and need to be delivered to QWindow
    // handlers before we process the corresponding posted Qt events.
    // Only the GUI thread delivers them; a QThread's dispatcher must not.
    const bool drainQpa = qzephyr_drain_qpa_events && QThread::isMainThread();
    if (drainQpa)
        qzephyr_drain_qpa_events();
    QCoreApplicationPrivate::sendPostedEvents(nullptr, 0, thisThreadData);

    int nevents = d->dispatchTimers();
    nevents += d->activateSocketNotifiers();

    const bool canWait = (flags & QEventLoop::WaitForMoreEvents)
                         && !d->interrupt.loadRelaxed()
                         && nevents == 0;

    if (canWait) {
        // Pick the soonest pending timer deadline; K_FOREVER means
        // "block until wakeUp() is raised".
        k_timeout_t wait_timeout = K_FOREVER;
        bool haveTimerDeadline = false;
        for (const ZephyrTimerInfo *info : std::as_const(d->timerDict)) {
            const k_ticks_t remaining = k_timer_remaining_ticks(&info->timer);
            if (!haveTimerDeadline || remaining < wait_timeout.ticks) {
                wait_timeout.ticks = remaining;
                haveTimerDeadline = true;
            }
        }

        // Bound the block to 50 ms.  QtQuick's basic render loop drives
        // continuous animation by re-arming a short (~16 ms) update timer each
        // frame; if that chain ever lapses, only the app's long-interval timers
        // remain and the loop would sleep for seconds, so the UI updates only
        // when an input (touch) happens to wake it.  Capping the wait makes the
        // loop re-check ~20x/s, so animations advance and repaint without input.
        const k_timeout_t cap = K_MSEC(50);
        if (!haveTimerDeadline || wait_timeout.ticks > cap.ticks)
            wait_timeout = cap;

        emit aboutToBlock();

#ifdef CONFIG_QT_EVENT_DISPATCHER_WAIT_ON_SOCKETS
        d->waitForEvents(static_cast<int>(k_ticks_to_ms_ceil32(wait_timeout.ticks)));
#else
        k_poll_event ev = d->wakeupEvent;
        ev.state = K_POLL_STATE_NOT_READY;
        k_poll(&ev, 1, wait_timeout);

        if (ev.state == K_POLL_STATE_SIGNALED) {
            k_poll_signal_reset(&d->wakeupSignal);
            d->wakeupRaised.storeRelaxed(0);
        }
#endif

        emit awake();

        if (drainQpa)
            qzephyr_drain_qpa_events();
        QCoreApplicationPrivate::sendPostedEvents(nullptr, 0, thisThreadData);
        nevents += d->dispatchTimers();
        nevents += d->activateSocketNotifiers();
    }

    return nevents > 0;
}

void QEventDispatcherZephyr::registerSocketNotifier(QSocketNotifier *notifier)
{
    Q_D(QEventDispatcherZephyr);
    Q_ASSERT(notifier);
    d->socketNotifiers.append(notifier);
}

void QEventDispatcherZephyr::unregisterSocketNotifier(QSocketNotifier *notifier)
{
    Q_D(QEventDispatcherZephyr);
    d->socketNotifiers.removeOne(notifier);
}

#ifdef CONFIG_QT_EVENT_DISPATCHER_WAIT_ON_SOCKETS
// Block until the wake-up eventfd or any registered socket is ready, or
// timeoutMs passes.  Only waits; activateSocketNotifiers() still decides
// what to deliver.
void QEventDispatcherZephyrPrivate::waitForEvents(int timeoutMs)
{
    if (wakeFd < 0) {
        // No eventfd (see the constructor): poll for wake-ups every few ms.
        k_msleep(qMin(timeoutMs, 5));
        return;
    }
    const int n = socketNotifiers.size();
    QVarLengthArray<struct pollfd, 9> fds(n + 1);
    fds[0].fd = wakeFd;
    fds[0].events = POLLIN;
    fds[0].revents = 0;
    for (int i = 0; i < n; ++i) {
        fds[i + 1].fd = static_cast<int>(socketNotifiers[i]->socket());
        fds[i + 1].revents = 0;
        switch (socketNotifiers[i]->type()) {
        case QSocketNotifier::Read:
            fds[i + 1].events = POLLIN;
            break;
        case QSocketNotifier::Write:
            fds[i + 1].events = POLLOUT;
            break;
        case QSocketNotifier::Exception:
            fds[i + 1].events = POLLPRI;
            break;
        }
    }

    const int ret = ::poll(fds.data(), n + 1, timeoutMs);
    if (ret < 0) {
        // Typically ENOMEM: CONFIG_ZVFS_POLL_MAX is smaller than the number of
        // notifiers plus one.  Say so once, and do not spin.
        if (!pollFailureReported) {
            pollFailureReported = true;
            qWarning("QEventDispatcherZephyr: poll() failed (errno %d) with %d descriptors; "
                     "CONFIG_ZVFS_POLL_MAX may be too small", errno, n + 1);
        }
        k_msleep(qMin(timeoutMs, 5));
        return;
    }
    if (fds[0].revents & POLLIN) {
        // Drain the eventfd first, then clear the coalescing flag (the order
        // the k_poll version used for its signal).  A wakeUp() between the two
        // steps sees the flag still set and writes nothing; what it announced is
        // delivered by the posted-event pass that follows this wait.  With the
        // opposite order the flag could stay set with an empty eventfd, and
        // every later wakeUp() would then be suppressed.
        zvfs_eventfd_t v;
        zvfs_eventfd_read(wakeFd, &v);
        wakeupRaised.storeRelaxed(0);
    }
}
#endif // CONFIG_QT_EVENT_DISPATCHER_WAIT_ON_SOCKETS

int QEventDispatcherZephyrPrivate::activateSocketNotifiers()
{
    if (socketNotifiers.isEmpty())
        return 0;

    const int n = socketNotifiers.size();
    QVarLengthArray<struct pollfd, 8> fds(n);
    for (int i = 0; i < n; ++i) {
        fds[i].fd = static_cast<int>(socketNotifiers[i]->socket());
        fds[i].revents = 0;
        switch (socketNotifiers[i]->type()) {
        case QSocketNotifier::Read:
            fds[i].events = POLLIN;
            break;
        case QSocketNotifier::Write:
            fds[i].events = POLLOUT;
            break;
        case QSocketNotifier::Exception:
            fds[i].events = POLLPRI;
            break;
        }
    }

    int ret = ::poll(fds.data(), n, 0);
    if (ret <= 0)
        return 0;

    QVarLengthArray<QSocketNotifier *, 8> ready;
    for (int i = 0; i < n; ++i) {
        if (fds[i].revents != 0)
            ready.append(socketNotifiers[i]);
    }

    int activated = 0;
    for (QSocketNotifier *sn : ready) {
        if (!socketNotifiers.contains(sn))
            continue;
        QEvent event(QEvent::SockAct);
        QCoreApplication::sendEvent(sn, &event);
        ++activated;
    }
    return activated;
}

void QEventDispatcherZephyr::registerTimer(Qt::TimerId timerId, Duration interval,
                                            Qt::TimerType timerType, QObject *object)
{
    Q_D(QEventDispatcherZephyr);
    Q_ASSERT(object);

    ZephyrTimerInfo *info = d->acquireTimerInfo();
    info->obj = object;
    info->timerId = timerId;
    info->interval = interval;
    info->timerType = timerType;
    info->expired.storeRelaxed(0);

    k_timer_init(&info->timer, &QEventDispatcherZephyrPrivate::timerCallback, nullptr);
    k_timer_user_data_set(&info->timer, info);

    d->timerDict.insert(timerId, info);

    // K_MSEC takes a 32-bit ms count.  Clamp negatives to 0 (timer fires
    // immediately) and very long intervals to INT32_MAX ms (~24 days).
    const auto ms = duration_cast<milliseconds>(interval).count();
    qint32 clamped;
    if (ms <= 0)
        clamped = 0;
    else if (ms >= std::numeric_limits<qint32>::max())
        clamped = std::numeric_limits<qint32>::max();
    else
        clamped = qint32(ms);
    k_timer_start(&info->timer, K_MSEC(clamped), K_MSEC(clamped));
}

// Hand out storage for a new timer, reusing a recycled ZephyrTimerInfo when
// one is idle so that timer memory is never round-tripped through the heap.
ZephyrTimerInfo *QEventDispatcherZephyrPrivate::acquireTimerInfo()
{
    if (!freePool.isEmpty())
        return freePool.takeLast();
    return new ZephyrTimerInfo;
}

// Stop a timer and park its ZephyrTimerInfo for deferred recycling.  Reusing
// the storage immediately would race the kernel timeout subsystem (the
// embedded k_timer's _timeout dnode may still be touched right after stop);
// recyclePending() returns it to the free pool at the top of the next
// processEvents() iteration, a quiescent point on the dispatcher thread.  The
// storage is never freed back to the heap, so even a stray late kernel write
// only ever lands on an inert k_timer.
void QEventDispatcherZephyrPrivate::retireTimer(ZephyrTimerInfo *info)
{
    k_timer_stop(&info->timer);
    info->obj = nullptr;          // ignore any stray late expiry in dispatchTimers
    pendingRecycle.append(info);
}

void QEventDispatcherZephyrPrivate::recyclePending()
{
    if (pendingRecycle.isEmpty())
        return;
    freePool.append(pendingRecycle);
    pendingRecycle.clear();
}

bool QEventDispatcherZephyr::unregisterTimer(Qt::TimerId timerId)
{
    Q_D(QEventDispatcherZephyr);
    ZephyrTimerInfo *info = d->timerDict.take(timerId);
    if (!info)
        return false;
    d->retireTimer(info);
    return true;
}

bool QEventDispatcherZephyr::unregisterTimers(QObject *object)
{
    Q_D(QEventDispatcherZephyr);
    if (!object)
        return false;
    bool any = false;
    const auto keys = d->timerDict.keys();
    for (Qt::TimerId id : keys) {
        ZephyrTimerInfo *info = d->timerDict.value(id);
        if (info && info->obj == object) {
            d->timerDict.remove(id);
            d->retireTimer(info);
            any = true;
        }
    }
    return any;
}

QList<QAbstractEventDispatcher::TimerInfoV2>
QEventDispatcherZephyr::timersForObject(QObject *object) const
{
    Q_D(const QEventDispatcherZephyr);
    QList<TimerInfoV2> result;
    for (const ZephyrTimerInfo *info : std::as_const(d->timerDict)) {
        if (info->obj == object)
            result.append({info->interval, info->timerId, info->timerType});
    }
    return result;
}

QAbstractEventDispatcher::Duration
QEventDispatcherZephyr::remainingTime(Qt::TimerId timerId) const
{
    Q_D(const QEventDispatcherZephyr);
    const ZephyrTimerInfo *info = d->timerDict.value(timerId);
    if (!info)
        return Duration::min();
    const k_ticks_t ticks = k_timer_remaining_ticks(&info->timer);
    return milliseconds(k_ticks_to_ms_floor64(ticks));
}

void QEventDispatcherZephyr::wakeUp()
{
    Q_D(QEventDispatcherZephyr);
    // Coalesce repeated wakeUp() calls between processEvents() iterations.
    if (d->wakeupRaised.fetchAndStoreRelaxed(1) == 0)
#ifdef CONFIG_QT_EVENT_DISPATCHER_WAIT_ON_SOCKETS
        if (d->wakeFd >= 0)
            zvfs_eventfd_write(d->wakeFd, 1);
#else
        k_poll_signal_raise(&d->wakeupSignal, 1);
#endif
}

void QEventDispatcherZephyr::interrupt()
{
    Q_D(QEventDispatcherZephyr);
    d->interrupt.storeRelaxed(1);
    wakeUp();
}

QT_END_NAMESPACE

// Q_OBJECT lives in the _p.h private header; include its moc here so the
// metaobject AND this polymorphic class's vtable (whose key function is
// moc-generated) are emitted in this TU.  Matches the upstream idiom used by
// qeventdispatcher_unix.cpp etc.  When qtbase builds this TU itself
// (QT_DEFER_ZEPHYR_RUNTIME=OFF) its AUTOMOC produces the moc; in the deferred
// Stage-2 Zephyr app build, where the app target's AUTOMOC is disabled, the
// qt-zephyr-port module generates this moc explicitly (see its CMakeLists).
#include "moc_qeventdispatcher_zephyr_p.cpp"
