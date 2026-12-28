// Copyright (C) 2025 The Qt Company Ltd.
// Copyright (C) 2026 Tasuku Suzuki.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#ifndef QEVENTDISPATCHER_ZEPHYR_P_H
#define QEVENTDISPATCHER_ZEPHYR_P_H

//
//  W A R N I N G
//  -------------
//
// This file is not part of the Qt API.  It exists purely as an
// implementation detail.  This header file may change from version to
// version without notice, or even be removed.
//
// We mean it.
//

#include <QtCore/qabstracteventdispatcher.h>
#include <QtCore/qlist.h>
#include <QtCore/qatomic.h>
#include <QtCore/private/qabstracteventdispatcher_p.h>
#include <QtCore/private/qtimerinfo_unix_p.h>

#include <zephyr/kernel.h>

class QSocketNotifier;

QT_BEGIN_NAMESPACE

class QEventDispatcherZephyrPrivate;

class Q_CORE_EXPORT QEventDispatcherZephyr : public QAbstractEventDispatcherV2
{
    Q_OBJECT
    Q_DECLARE_PRIVATE(QEventDispatcherZephyr)

public:
    explicit QEventDispatcherZephyr(QObject *parent = nullptr);
    ~QEventDispatcherZephyr() override;

    bool processEvents(QEventLoop::ProcessEventsFlags flags) override;

    void registerSocketNotifier(QSocketNotifier *notifier) override;
    void unregisterSocketNotifier(QSocketNotifier *notifier) override;

    void registerTimer(Qt::TimerId timerId, Duration interval, Qt::TimerType timerType,
                       QObject *object) override;
    bool unregisterTimer(Qt::TimerId timerId) override;
    bool unregisterTimers(QObject *object) override;
    QList<TimerInfoV2> timersForObject(QObject *object) const override;
    Duration remainingTime(Qt::TimerId timerId) const override;

    void wakeUp() override;
    void interrupt() override;

protected:
    QEventDispatcherZephyr(QEventDispatcherZephyrPrivate &dd, QObject *parent = nullptr);
};

class Q_CORE_EXPORT QEventDispatcherZephyrPrivate : public QAbstractEventDispatcherPrivate
{
    Q_DECLARE_PUBLIC(QEventDispatcherZephyr)

public:
    QEventDispatcherZephyrPrivate();
    ~QEventDispatcherZephyrPrivate() override;

    // Qt's timer list, as in the Unix and Glib dispatchers: it keeps the
    // timers in the order of their deadlines (and of their start, for equal
    // deadlines), handles the timer types, does not start a timer again while
    // its timerEvent() runs, and gives the time to the next deadline, which
    // processEvents() waits for.  No kernel timer is involved.
    QTimerInfoList timerList;

    // wakeUp() may be called from any thread (including ISR context);
    // processEvents() blocks via k_poll on this signal.
    k_poll_signal wakeupSignal{};
    k_poll_event wakeupEvent{};

#ifdef CONFIG_QT_EVENT_DISPATCHER_WAIT_ON_SOCKETS
    // eventfd that wakeUp() writes; processEvents() waits on it and on the
    // socket notifiers with one poll().
    int wakeFd = -1;
    bool pollFailureReported = false;
    void waitForEvents(int timeoutMs);
#endif

    QAtomicInt interrupt{0};
    QAtomicInt wakeupRaised{0};

    QList<QSocketNotifier *> socketNotifiers;
    int activateSocketNotifiers();
};

QT_END_NAMESPACE

#endif // QEVENTDISPATCHER_ZEPHYR_P_H
