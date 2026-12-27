// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
// Qt-Security score:significant reason:default

#ifndef QMONOTONICCLOCK_P_H
#define QMONOTONICCLOCK_P_H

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

#include <QtCore/private/qglobal_p.h>

#include <chrono>

#ifdef Q_OS_ZEPHYR
// The kernel's uptime in nanoseconds, from the Zephyr module of the
// application (a weak hook: Qt's Stage 1 is built without Zephyr's
// headers). With a C library that implements clock_gettime() on top of
// Zephyr, std::chrono::steady_clock is the same clock; with the host's C
// library (board native_sim) it is the host's clock, while Zephyr's
// timers, and so QTimer, run on simulated time.
extern "C" __attribute__((weak)) long long qzephyr_monotonic_nsecs(void);
#endif

QT_BEGIN_NAMESPACE

namespace QtPrivate {

// The clock of QElapsedTimer and QDeadlineTimer: std::chrono::steady_clock,
// or on Zephyr the kernel's clock when the application provides it.
inline std::chrono::steady_clock::time_point monotonicNow() noexcept
{
#ifdef Q_OS_ZEPHYR
    if (qzephyr_monotonic_nsecs) {
        using namespace std::chrono;
        return steady_clock::time_point(
                duration_cast<steady_clock::duration>(nanoseconds(qzephyr_monotonic_nsecs())));
    }
#endif
    return std::chrono::steady_clock::now();
}

} // namespace QtPrivate

QT_END_NAMESPACE

#endif // QMONOTONICCLOCK_P_H
