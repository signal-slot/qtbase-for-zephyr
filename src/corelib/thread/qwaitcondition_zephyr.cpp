// Copyright (C) 2016 The Qt Company Ltd.
// Copyright (C) 2016 Intel Corporation.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
// Qt-Security score:significant reason:default

// QWaitCondition on Zephyr's kernel objects.
//
// This is qwaitcondition_unix.cpp with a k_mutex and a k_condvar in place of
// the pthread mutex and condition variable. Zephyr's POSIX layer takes those
// from fixed pools (CONFIG_MAX_PTHREAD_MUTEX_COUNT, ..._COND_COUNT), and Qt
// makes a QWaitCondition for every QFuture (two in QFutureInterfaceBase), every
// QThread and every contended QSemaphore: a few hundred futures used up the
// pools, the next QWaitCondition failed to initialize, and its waiters hung.
// The kernel objects live in QWaitConditionPrivate, so there is no limit but
// memory.
//
// Like qthread_zephyr.cpp, this file includes <zephyr/kernel.h>, which only
// exists inside a Zephyr application build, so the Zephyr module compiles it
// into the application (Stage 2), not into libQt6Core.a. QWaitCondition holds
// only a pointer to its private part, so Qt built without the Zephyr headers
// needs nothing of it.

#include "qwaitcondition.h"

#include "qdeadlinetimer.h"
#include "qmutex.h"
#include "qreadwritelock.h"

#include "qreadwritelock_p.h"

#include <zephyr/kernel.h>

#include <limits>

QT_BEGIN_NAMESPACE

class QWaitConditionPrivate
{
public:
    struct k_mutex mutex;
    struct k_condvar cond;
    int waiters = 0;
    int wakeups = 0;

    QWaitConditionPrivate()
    {
        k_mutex_init(&mutex);
        k_condvar_init(&cond);
    }

    // Called with mutex locked; returns with it unlocked.
    bool wait(QDeadlineTimer deadline)
    {
        int code;
        forever {
            k_timeout_t timeout = K_FOREVER;
            if (!deadline.isForever()) {
                // Rounded up: never wake before the deadline.
                const qint64 ns = qMax<qint64>(deadline.remainingTimeNSecs(), 0);
                timeout = K_TICKS(k_ticks_t(k_ns_to_ticks_ceil64(uint64_t(ns))));
            }
            code = k_condvar_wait(&cond, &mutex, timeout);
            if (code == 0 && wakeups == 0) {
                // spurious wakeup
                continue;
            }
            break;
        }

        Q_ASSERT_X(waiters > 0, "QWaitCondition::wait", "internal error (waiters)");
        --waiters;
        if (code == 0) {
            Q_ASSERT_X(wakeups > 0, "QWaitCondition::wait", "internal error (wakeups)");
            --wakeups;
        }
        k_mutex_unlock(&mutex);

        // k_condvar_wait() fails only with -EAGAIN, the timeout.
        return code == 0;
    }
};

QWaitCondition::QWaitCondition()
    : d(new QWaitConditionPrivate)
{
}

QWaitCondition::~QWaitCondition()
{
    delete d;
}

void QWaitCondition::wakeOne()
{
    k_mutex_lock(&d->mutex, K_FOREVER);
    d->wakeups = qMin(d->wakeups + 1, d->waiters);
    k_condvar_signal(&d->cond);
    k_mutex_unlock(&d->mutex);
}

void QWaitCondition::wakeAll()
{
    k_mutex_lock(&d->mutex, K_FOREVER);
    d->wakeups = d->waiters;
    k_condvar_broadcast(&d->cond);
    k_mutex_unlock(&d->mutex);
}

bool QWaitCondition::wait(QMutex *mutex, unsigned long time)
{
    if (time == std::numeric_limits<unsigned long>::max())
        return wait(mutex, QDeadlineTimer(QDeadlineTimer::Forever));
    return wait(mutex, QDeadlineTimer(time));
}

bool QWaitCondition::wait(QMutex *mutex, QDeadlineTimer deadline)
{
    if (!mutex)
        return false;

    k_mutex_lock(&d->mutex, K_FOREVER);
    ++d->waiters;
    mutex->unlock();

    bool returnValue = d->wait(deadline);

    mutex->lock();

    return returnValue;
}

bool QWaitCondition::wait(QReadWriteLock *readWriteLock, unsigned long time)
{
    if (time == std::numeric_limits<unsigned long>::max())
        return wait(readWriteLock, QDeadlineTimer(QDeadlineTimer::Forever));
    return wait(readWriteLock, QDeadlineTimer(time));
}

bool QWaitCondition::wait(QReadWriteLock *readWriteLock, QDeadlineTimer deadline)
{
    auto prep = [&] {
        // unlocked by d->wait() below
        k_mutex_lock(&d->mutex, K_FOREVER);
        ++d->waiters;
    };
    auto wait = [&] { return d->wait(deadline); };
    return QReadWriteLockPrivate::waitConditionWait(readWriteLock, prep, wait);
}

QT_END_NAMESPACE
