# Copyright (C) 2024 The Qt Company Ltd.
# SPDX-License-Identifier: BSD-3-Clause
add_subdirectory(icons)

# The tasking code runs programs with QProcess.
if (NOT INTEGRITY AND QT_FEATURE_process AND TARGET Qt6::Network AND TARGET Qt6::Concurrent)
    add_subdirectory(downloader)
endif()
