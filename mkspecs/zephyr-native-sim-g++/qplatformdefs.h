// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#ifndef QPLATFORMDEFS_H
#define QPLATFORMDEFS_H

// Stage 1 platform definitions for Zephyr's native_sim (native_sim/native/64).
//
// native_sim builds Zephyr with the host's compiler and the host's C library
// (CONFIG_EXTERNAL_LIBC), so these are glibc's headers. Unlike the SDK's
// newlib and picolibc, glibc has lstat(), renameat(), getpagesize() and
// <sys/socket.h>; none of the substitutes of the other Zephyr mkspecs is
// needed. As in those mkspecs, no <zephyr/...> header is included: they
// need the autoconf.h that exists only inside a Zephyr build (Stage 2).

#include "qglobal.h"

#include <sys/types.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#include <limits.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <signal.h>
#include <time.h>
#include <dirent.h>
// QtNetwork's socket engine calls ioctl(FIONREAD) and expects this header
// to declare it, as linux-g++'s does.
#include <sys/ioctl.h>

#include "../common/posix/qplatformdefs.h"

#endif // QPLATFORMDEFS_H
