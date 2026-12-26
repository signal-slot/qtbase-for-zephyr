// Copyright (C) 2026 Signal Slot Inc.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include <QtTest/private/qtestcrashhandler_p.h>

#include <QtTest/qtestcase.h>
#include <QtTest/private/qtestlog_p.h>

#include <stdio.h>

// Zephyr has no signals for faults, no core dumps, no fork() and no
// debugger to start: a fault ends in Zephyr's fatal error handler, which
// prints the registers and the faulting thread itself. So the crash handler
// has nothing to install here (FatalSignalHandler is the empty class of
// qtestcrashhandler_p.h). Only the watchdog of a build with threads uses
// printTestRunTime(); it runs in a thread, not in a signal handler, so
// stdio is fine.

QT_BEGIN_NAMESPACE

namespace QTest {
namespace CrashHandler {

bool alreadyDebugging()
{
    return false;
}

void maybeDisableCoreDump()
{
}

void prepareStackTrace()
{
}

void printTestRunTime()
{
    const int msecsFunctionTime = qRound(QTestLog::msecsFunctionTime());
    const int msecsTotalTime = qRound(QTestLog::msecsTotalTime());
    const char *const name = QTest::currentTestFunction();
    fprintf(stderr, "\n         %s function time: %dms, total time: %dms\n",
            name ? name : "[Non-test]", msecsFunctionTime, msecsTotalTime);
}

void generateStackTrace(quintptr)
{
}

} // namespace CrashHandler
} // namespace QTest

QT_END_NAMESPACE
